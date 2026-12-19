#include "scene_fx.hpp"
#include "performance/effect_reads.hpp"
#include "terrain_capture.hpp"
#include "sky_cycle.hpp"
#include "grass_bounds.hpp"
#include "performance/shadow_bounds.hpp"
#include <generated/scene_shaders.hpp>
#include <generated/shadow_shaders.hpp>
#include "generated/terrain_cloud_art.hpp"
#include "generated/emitter_catalog.hpp"
#include "generated/foliage_catalog.hpp"
#include "generated/grass_catalog.hpp"
#include "generated/material_catalog.hpp"
#include "generated/sun_catalog.hpp"
#include "generated/overlay_catalog.hpp"
#include "generated/surface_catalog.hpp"
#include <array>
#include <bit>
#include <cstring>
#include <cstdio>
#include <limits>
#ifdef FENB_DIAGNOSTICS
#include "pipeline_probe.hpp"
#endif
namespace {
// Preserve the cutout bit. The upper word is unused for vegetation.
constexpr DWORD DryBushTag = 1024u | (1u << 16);
float distanceSquared(const float *a,const float *b) {
    float sum=0;
    for(int i=0;i<3;++i)sum+=(a[i]-b[i])*(a[i]-b[i]);
    return sum;
}
constexpr unsigned CloudTileSize = 512;
constexpr D3DSAMPLERSTATETYPE CloudSamplers[] = {
    D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV, D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER
};
struct PointSampler {
    IDirect3DDevice9 *device;
    DWORD slot, min = 0, mag = 0;
    PointSampler(IDirect3DDevice9 *d, DWORD s) : device(d), slot(s) {
        device->GetSamplerState(slot, D3DSAMP_MINFILTER, &min);
        device->GetSamplerState(slot, D3DSAMP_MAGFILTER, &mag);
        device->SetSamplerState(slot, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        device->SetSamplerState(slot, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    }
    ~PointSampler() {
        device->SetSamplerState(slot, D3DSAMP_MINFILTER, min);
        device->SetSamplerState(slot, D3DSAMP_MAGFILTER, mag);
    }
};
float LightLuminance(const D3DCOLORVALUE &color) {
    return color.r * .2126f + color.g * .7152f + color.b * .0722f;
}
float Daylight(const D3DCOLORVALUE &color) {
    return std::clamp((LightLuminance(color) - .12f) / .38f, 0.f, 1.f);
}
// Use the scene light, including server time and transitions, even with the sun off screen.
float ClearDayStrength(const Settings &s, float daylight) {
    if (!s.sky || s.snowOvercast)
        return 0.f;
    const float precipitation = s.weatherOverride && s.weatherType != 0 ? s.weatherIntensity * .01f : 0.f;
    return s.skyStrength * daylight * (1.f - .8f * precipitation);
}
} // namespace

bool SceneFX::Target::make(IDirect3DDevice9 *d, UINT w, UINT h, D3DFORMAT f) {
    if (texture.p && width == w && height == h && format == f)
        return true;
    clear();
    if (FAILED(
            d->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, f, D3DPOOL_DEFAULT, texture.out(), nullptr)) ||
        FAILED(texture->GetSurfaceLevel(0, surface.out()))) {
        clear();
        return false;
    }
    width = w;
    height = h;
    format = f;
    return true;
}
bool SceneFX::programs() {
#define PROGRAM(member, entry)                                                                               \
    if (!member.p && FAILED(device_->CreatePixelShader(Shader##entry, member.out())))                        \
        return false;
    PROGRAM(aoPS_, SceneAO)
    PROGRAM(rayPS_, SceneRays)
    PROGRAM(raySourcePS_, SceneRaySource)
    PROGRAM(compositePS_, SceneComposite)
    PROGRAM(dofPS_, SceneDoF)
    PROGRAM(lumaPS_, Luminance)
    PROGRAM(reducePS_, Reduce)
    PROGRAM(adaptPS_, Adapt)
    PROGRAM(skyPS_, SkyPS)
    PROGRAM(flarePS_, FlarePS)
    PROGRAM(skyMeanPS_, SkyMean)
    PROGRAM(emitterPS_, EmitterPS)
    PROGRAM(sumPS_, EmitterSum)
    PROGRAM(localPS_, EmitterLighting)
    PROGRAM(fxaaPS_, FXAA)
#undef PROGRAM
    if (!emitterVS_.p && FAILED(device_->CreateVertexShader(ShaderEmitterVS, emitterVS_.out())))
        return false;
    return skyVS_.p || SUCCEEDED(device_->CreateVertexShader(ShaderSkyVS, skyVS_.out()));
}
void SceneFX::beginFrame(bool flaris, float skyMinutes, ULONGLONG windMs, bool backbufferClear,
                         uint64_t worldKey, bool water, bool paving, bool fastFrame) {
    if (fastFrame != fastFrame_) {
        surfaceTrace_.clear();
        clearShadowScenery();
        shadowHistory_ = {};
    }
    fastFrame_ = fastFrame;
    // The water shader already samples a depth trace and the reflected sky.
    // Avoid maintaining a second full set of bank and scenery submissions.
    if (fastFrame_) water = false;
    if (!backbufferClear) {
        ++sceneryFrame_;
        shadowFallback_ = shadowFrame_ && !shadowApplied_;
        // A backbuffer Clear may follow the native shadow pass within this Present.
        nativeShadowMap_.out();
    }
    if (worldKey != sceneryWorld_ || flaris != flaris_ || !water) releaseRiver();
    if (!backbufferClear && !surfaceCaptured_ && !pavingScenery_.empty()) pavingScenery_.clear();
    if (worldKey != sceneryWorld_ || flaris != flaris_ || !paving) pavingScenery_.clear();
    if (worldKey != sceneryWorld_ || flaris != flaris_ || (!backbufferClear && !shadowFrame_))
        clearShadowScenery();
    if (worldKey != sceneryWorld_) {
        for (auto &map : shadows_) map.phaseValid = false;
        shadowHistory_ = {};
        cachedBulbs_ = 0;
        memset(sources_, 0, sizeof(sources_));
        sourceOriginValid_ = false;
    }
    sceneryWorld_ = worldKey;
    resetShadows(false);
    // Keep both representations of midnight bit-identical before computing
    // texture gradients. Adding 1 to wrapped UVs can change subtexel rounding.
    lampWeight_ = sky_cycle::lampWeight(skyMinutes);
    skyMinutes_ = skyMinutes == 1440.f ? 0.f : skyMinutes;
    // Sample once for the visible sky, cubemap and water. Freezing the
    // lighting clock still lets wind travel one tile per real hour.
    weatherSeen_ = false;
    std::fill_n(weatherLevels_, 4, 0.f);
    weatherSeconds_ = float(windMs % 512000) * .001f;
    cloudPhase_ = skyMinutes_ / 1440.f + float(windMs % 3600000) / 3600000.f;
    if (cloudPhase_ >= 1.f) cloudPhase_ -= 1.f;
    skyCycleBlend_ = 0;
    dynamicSky_ = false;
    flaris_ = flaris;
    endGrassDepth();
    endTerrainCloud();
    terrainCloudSeen_ = false;
    terrainCloudDraws_.clear();
    worldDepth_.out();
    skyEnvironment_.out();
    camera_ = depthReady_ = emitters_ = false;
    skyApplied_ = sunOnScreen_ = false;
    skyBackdropReady_ = false;
    surfaceCaptured_ = false;
    surfaceMaskNeedsClear_ = true;
    surfaceCommands_.clear();
    mirrorDraws_.clear();
    riverDraws_.clear();
    // Present advances the water history. The client's subsequent full Clear
    // restarts world rendering within that same interval, often before any
    // tiles have been drawn. Keep the sample grid and verified placements.
    if (levelWritten_) {
        riverCapture_ = true;
        dryFrames_ = 0;
    } else if (!backbufferClear && water) {
        // A brief tilt can omit every tile. Keep only the plane and geometry
        // available for the return frame, never the previous mirror image.
        ++dryFrames_;
        if (dryFrames_ >= 6) releaseRiver(dryFrames_ >= 30);
    }
    riverCount_ = riverTriangles_ = bankCount_ = bankTriangles_ = 0;
    riverReady_ = riverFailed_ = levelWritten_ = riverSeen_ = false;
    mirrorCount_ = mirrorTriangles_ = 0;
    mirrorReady_ = mirrorFailed_ = false;
    streetSeen_ = raisedPavingSeen_ = pairedMirror_ = false;
    lights_ = glows_ = emitterDraws_ = 0;
    characterFilter_.beginFrame();
    ++sourceFrame_;
    depth_.beginFrame(true);
}
void SceneFX::invalidate() {
    resetShadows(true);
    characterFilter_.clear();
    releaseMirror();
    releaseRiver();
    riverVS_.out(); riverPS_.out(); levelVS_.out(); levelPS_.out(); riverBlockPS_.out(); riverPlanePS_.out();
    riverLayerVS_.out();
    mirrorVS_.out(); mirrorPS_.out(); mirrorPlanePS_.out();
    surfaceCommands_.clear();
    commandPool_.release();
    surfaceMask_.clear(); surfaceMaskDepth_.out(); surfaceOutput_.clear(); surfaceTrace_.clear();
    surfaceVS_.out(); surfaceMaskPS_.out(); surfacePS_.out(); surfaceResolvePS_.out(); puddleRipplePS_.out();
    smaa_.invalidate();
    endSky();
    endFoliage();
    depth_.invalidate();
    output_.clear();
    skyBackdrop_.clear();
    for (auto &t : skyMean_) t.clear();
    skyMeanPS_.out();
    ao_.clear();
    rays_.clear();
    raySource_.clear();
    for (auto &t : luma_)
        t.clear();
    for (auto &t : exposure_)
        t.clear();
    for (auto &t : balance_)
        t.clear();
    balanceTime_ = 0;
    exposureTime_ = 0;
    exposureIndex_ = 0;
    for (auto &t : emitterColor_)
        t.clear();
    for (auto &t : emitterPosition_)
        t.clear();
    localField_.clear();
    cachedBulbs_ = 0;
    memset(sources_, 0, sizeof(sources_));
    sourceOriginValid_ = false;
    aoPS_.out();
    rayPS_.out();
    raySourcePS_.out();
    compositePS_.out();
    dofPS_.out();
    lumaPS_.out();
    reducePS_.out();
    adaptPS_.out();
    skyPS_.out();
    skyCyclePS_.out();
    dynamicSky_ = false;
    weatherReady_ = false;
    weatherSeeds_.out(); weatherVS_.out(); weatherPS_.out(); weatherAirPS_.out(); weatherDustPS_.out();
    cirrus_.out();
    cirrusFailed_ = false;
    terrainCloudPS_.out();
    terrainCloudCoveragePS_.out();
    terrainCloudArt_.out();
    terrainCloudArtKey_ = -1;
    terrainCloudArtBytes_ = 0;
    terrainCloudCoverage_.clear();
    flarePS_.out();
    skyVS_.out();
    emitterPS_.out();
    emitterVS_.out();
    sumPS_.out();
    localPS_.out();
    fxaaPS_.out();
    beginFrame();
}
void SceneFX::releasePost() {
    weatherReady_ = false;
    weatherSeeds_.out();
    resetShadows(true);
    characterFilter_.clear();
    releaseMirror();
    terrainCloudCoverage_.clear();
    surfaceCommands_.clear();
    surfaceMask_.clear(); surfaceMaskDepth_.out(); surfaceOutput_.clear(); surfaceTrace_.clear(); surfaceCaptured_ = false;
    skyEnvironment_.out();
    smaa_.invalidate();
    depth_.invalidate();
    output_.clear();
    skyBackdrop_.clear();
    for (auto &t : skyMean_) t.clear();
    ao_.clear();
    rays_.clear();
    raySource_.clear();
    for (auto &t : luma_)
        t.clear();
    for (auto &t : exposure_)
        t.clear();
    for (auto &t : balance_)
        t.clear();
    balanceTime_ = 0;
    for (auto &t : emitterColor_)
        t.clear();
    for (auto &t : emitterPosition_)
        t.clear();
    localField_.clear();
    cachedBulbs_ = 0;
    memset(sources_, 0, sizeof(sources_));
    sourceOriginValid_ = false;
    exposureTime_ = 0;
    emitters_ = depthReady_ = false;
}
size_t SceneFX::bytes() const {
    size_t n =
        depth_.bytes() + output_.bytes() + ao_.bytes() + rays_.bytes() + raySource_.bytes() +
        smaa_.bytes() + skyBackdrop_.bytes() + terrainCloudCoverage_.bytes();
    if (weatherSeeds_.p) n += WeatherBufferBytes;
    if (cirrus_.p) n += 4 * (CloudTileSize * CloudTileSize * 4 - 1) / 3;
    for (auto &t : luma_)
        n += t.bytes();
    for (auto &t : skyMean_) n += t.bytes();
    for (auto &t : exposure_)
        n += t.bytes();
    for (auto &t : balance_)
        n += t.bytes();
    for (auto &t : emitterColor_)
        n += t.bytes();
    for (auto &t : emitterPosition_)
        n += t.bytes();
    n += shadowMask_.bytes() + shadowOutput_.bytes() + previousMask_.bytes();
    for (const auto &map : shadows_) n += map.target.bytes() + (map.depth.p ? size_t(map.size)*map.size*4 : 0);
    n += terrainCloudArtBytes_;
    if (surfaceMaskDepth_.p) n += size_t(surfaceMask_.width) * surfaceMask_.height * 4;
    n += riverSamples_.bytes() + (sampleDepth_.p ? riverSamples_.width * riverSamples_.height * 2 : 0);
    n += riverLevel_.bytes() + riverBlocks_.bytes() + riverColor_.bytes() * (riverDepth_.p ? 2 : 1);
    return n + localField_.bytes() + surfaceMask_.bytes() + surfaceOutput_.bytes() + surfaceTrace_.bytes() +
           mirrorPlane_.bytes() + mirrorColor_.bytes() * (mirrorDepth_.p ? 2 : 1);
}
void SceneFX::observe(const Settings &s) {
    if (camera_ || (!s.weatherEnabled() && !s.ssao && !s.sunRays && !s.fog && !s.dof && !localLights(s) && !s.lightingBalance &&
                    s.nightFoliage <= 0 && !s.surfaceReflections && !s.puddles && !s.grass && !s.waterV2 &&
                    !s.shadowsActive() && !(s.sfx && s.sfxSmoothAura && s.sfxAura > 0)))
        return;
    DWORD z = 0;
    device_->GetRenderState(D3DRS_ZWRITEENABLE, &z);
    if (!z)
        return;
    device_->GetRenderState(D3DRS_ZENABLE, &z);
    if (!z)
        return;
    D3DMATRIX v{}, p{};
    if (FAILED(device_->GetTransform(D3DTS_VIEW, &v)) ||
        FAILED(device_->GetTransform(D3DTS_PROJECTION, &p)) || std::abs(p._34 - 1) > .001f ||
        std::abs(p._44) > .001f || !std::isfinite(p._31) || !std::isfinite(p._32) || p._11 <= 0 || p._22 <= 0)
        return;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            float dot = 0;
            for (int k = 0; k < 3; ++k)
                dot += v.m[i][k] * v.m[j][k];
            if (std::abs(dot - (i == j ? 1.f : 0.f)) > .01f)
                return;
        }
    // ZENABLE can remain set while the client temporarily detaches its depth
    // surface. Do not latch that pass as the only camera for the entire frame.
    Com<IDirect3DSurface9> target;
    D3DSURFACE_DESC color{}, depth{};
    if (FAILED(device_->GetViewport(&viewport_)) ||
        FAILED(device_->GetDepthStencilSurface(worldDepth_.out())) || !worldDepth_.p ||
        FAILED(worldDepth_->GetDesc(&depth)) || FAILED(device_->GetRenderTarget(0, target.out())) ||
        FAILED(target->GetDesc(&color)) || depth.Width != color.Width || depth.Height != color.Height)
        return;
    view_ = v;
    projection_ = p;
    camera_ = true;
    // This call precedes the first opaque world draw, so the target still contains the real sky.
    if (s.fog) {
        skyBackdropReady_ =
            skyBackdrop_.make(device_, color.Width, color.Height) &&
            SUCCEEDED(device_->StretchRect(target, nullptr, skyBackdrop_.surface, nullptr, D3DTEXF_NONE));
        DWORD enabled = 0, mode = 0, start = 0, end = 0, range = 0;
        device_->GetRenderState(D3DRS_FOGENABLE, &enabled);
        device_->GetRenderState(D3DRS_FOGTABLEMODE, &mode);
        if (!mode)
            device_->GetRenderState(D3DRS_FOGVERTEXMODE, &mode);
        device_->GetRenderState(D3DRS_FOGSTART, &start);
        device_->GetRenderState(D3DRS_FOGEND, &end);
        device_->GetRenderState(D3DRS_RANGEFOGENABLE, &range);
        DWORD packedFog=0;
        device_->GetRenderState(D3DRS_FOGCOLOR,&packedFog);
        for(int i=0;i<3;++i)nativeFogColor_[i]=float((packedFog>>(16-i*8))&255)/255;
        nativeFog_[0] = enabled && mode == D3DFOG_LINEAR ? 1.f : 0.f;
        memcpy(&nativeFog_[1], &start, 4);
        memcpy(&nativeFog_[2], &end, 4);
        nativeFog_[3] = range ? 1.f : 0.f;
    } else
        skyBackdrop_.clear();
    for (int axis = 0; axis < 3; ++axis)
        eye_[axis] = -(v._41 * v.m[axis][0] + v._42 * v.m[axis][1] + v._43 * v.m[axis][2]);
    locateScenery(s);
    if (localLights(s) && (sourceOriginValid_ || cachedBulbs_) &&
        (std::abs(eye_[0] - sourceOrigin_[0]) > 256 ||
         std::abs(eye_[1] - sourceOrigin_[1]) > 256 ||
         std::abs(eye_[2] - sourceOrigin_[2]) > 256)) {
        // The atlas stores FP16 positions relative to this origin. A distant map transition
        // must not reuse quantized old-map positions or its still-live source slots. Rebase
        // before capturing new lights; the next capture clears both atlas attachments.
        // A generous cell margin avoids resetting lights at every ordinary cell crossing.
        cachedBulbs_ = 0;
        memset(sources_, 0, sizeof(sources_));
        sourceOriginValid_ = false;
        emitters_ = false;
    }
    BOOL on = FALSE;
    sunValid_ = SUCCEEDED(device_->GetLight(0, &sun_)) && SUCCEEDED(device_->GetLightEnable(0, &on)) && on &&
                sun_.Type == D3DLIGHT_DIRECTIONAL;
    // Keep evening mist additive. Use the same light sample across all
    // particles in a frame, including deferred batches and fan reuse.
    const float t = sunValid_ ? std::clamp((LightLuminance(sun_.Diffuse) - .30f) / .42f, 0.f, 1.f) : 0.f;
    trailDaylight_ = t*t*(3.f-2.f*t);
    DWORD ambient = 0;
    device_->GetRenderState(D3DRS_AMBIENT, &ambient);
    const float *sunColor = &sun_.Diffuse.r;
    for (int i = 0; i < 3; ++i)
        illumination_[i] = std::clamp(
            float((ambient >> (16 - i * 8)) & 255) / 255 + (sunValid_ ? sunColor[i] : 0), .025f, 1.f);
    if (localLights(s))
        for (DWORD i = 0; i < 8; ++i) {
            D3DLIGHT9 l{};
            on = FALSE;
            if (FAILED(device_->GetLight(i, &l)) || FAILED(device_->GetLightEnable(i, &on)) || !on ||
                l.Type != D3DLIGHT_POINT || l.Range <= 0)
                continue;
            for (int axis = 0; axis < 3; ++axis)
                positions_[lights_][axis] = l.Position.x * v.m[0][axis] + l.Position.y * v.m[1][axis] +
                                            l.Position.z * v.m[2][axis] + v.m[3][axis];
            positions_[lights_][3] = l.Range;
            memcpy(colors_[lights_], &l.Diffuse, 16);
            attenuation_[lights_][0] = l.Attenuation0;
            attenuation_[lights_][1] = l.Attenuation1;
            attenuation_[lights_][2] = l.Attenuation2;
            ++lights_;
        }
}
void SceneFX::addCharacterLight(const CharacterLight &light) {
    if (camera_ && lampWeight_ > 0) characterFilter_.add(light);
}
bool SceneFX::prepare(UINT width, UINT height, const Settings &s) {
    if (!s.fog) {
        skyBackdrop_.clear();
        for (auto &t : skyMean_) t.clear();
        skyBackdropReady_ = false;
    }
    if (!s.fog || terrainCloudDraws_.empty())
        terrainCloudCoverage_.clear();
    if (!s.smaa)
        smaa_.invalidate();
    if (!s.shadowsActive()) resetShadows(true);
    weatherReady_ = false;
    if (!s.weatherEnabled()) weatherSeeds_.out();
    const bool geometry = weatherSeen_ || s.shadowsActive() || s.ssao || s.sunRays || s.fog || s.dof || localLights(s) || s.surfaceReflections || s.puddles;
    if (!s.sceneQuality || !s.surfaceReflections || s.surfaceStrength <= 0) releaseMirror();
    if ((!s.surfaceReflections || s.surfaceStrength<=0) && !s.puddles) {
        surfaceCommands_.clear();
        surfaceMask_.clear(); surfaceMaskDepth_.out(); surfaceOutput_.clear(); surfaceTrace_.clear(); surfaceCaptured_ = false;
    }
    if (!localLights(s) && (sourceOriginValid_ || cachedBulbs_ || localField_.texture.p || emitterColor_[0].texture.p)) {
        for (auto &t : emitterColor_)
            t.clear();
        for (auto &t : emitterPosition_)
            t.clear();
        localField_.clear();
        cachedBulbs_ = 0;
        memset(sources_, 0, sizeof(sources_));
        sourceOriginValid_ = false;
    }
    const auto now = GetTickCount64();
    if (!camera_ || !localLights(s) || !s.characterLights || !s.sfx || s.sfxAura<=0)
        characterFilter_.clear();
    else
        characterFilter_.resolve(view_,eye_,now);
    glows_=characterFilter_.count;
    for (unsigned slot=0; slot<glows_; ++slot) {
        const auto &light=characterFilter_.lights[slot];
        const bool armor=light.kind==7;
        // Body particles sit higher than weapon particles. Give the aura
        // a wider footprint without raising the elemental intensity cap.
        for (int i=0; i<3; ++i) {
            glowPositions_[slot][i]=light.position[i];
            glowColors_[slot][i]=light.color[i]*light.power*(armor?1.32f:1.f);
        }
        const float radius=((armor?2.85f:2.2f)+3.f*light.power)*s.localRange;
        glowPositions_[slot][3]=1.f/std::max(.01f,radius);
        glowColors_[slot][3]=light.power;
    }
    selectBulbs(s.localRange);
    // Slots remain stable in the atlas. Only visit live ones per receiver.
    activeCount_ = 0;
    for (unsigned i = 0; localLights(s) && i < 32; ++i) {
        const auto &slot = sources_[i];
        if (!slot.active(now)) continue;
        // A late billboard on an already lit shade must not double its light.
        if (!slot.mask && std::any_of(bulbs_,bulbs_+cachedBulbs_,[&](const Bulb &b) {
                return distanceSquared(slot.anchor,b.position)<.64f;
            })) continue;
        auto &entry = activeSources_[activeCount_++];
        entry[0] = (float(i % 8) + .5f) / 8;
        entry[1] = (float(i / 8) + .5f) / 4;
        entry[2] = slot.persistent ? 1.f : std::min(1.f, float(500 - (now - slot.seen)) / 400);
        // A window atlas can span several faces of the same building.
        entry[3] = slot.mask ? 1.4f : 1.f;
    }
    emitters_ = activeCount_ != 0 || bulbCount_ != 0;
    depthReady_ = geometry && camera_ && worldDepth_.p && depth_.capture(width, height, worldDepth_);
#ifdef FENB_DIAGNOSTICS
    // Report transitions only. A capture can then distinguish camera rejection
    // from a driver resolve or shader failure without logging every draw.
    const unsigned depthStatus = unsigned(camera_) | (unsigned(worldDepth_.p != nullptr) << 1) |
                                 (unsigned(depthReady_) << 2);
    static thread_local unsigned previousDepthStatus = ~0u;
    static thread_local unsigned depthReports = 0;
    if (depthStatus != previousDepthStatus && depthReports < 16) {
        ++depthReports;
        previousDepthStatus = depthStatus;
        char line[160]{};
        std::snprintf(line, sizeof(line), "Scene depth: camera=%u source=%u copied=%u size=%ux%u.",
                      unsigned(camera_), unsigned(worldDepth_.p != nullptr), unsigned(depthReady_), width, height);
        Log(line);
    }
#endif
    if (!geometry)
        depth_.invalidate();
    if (!depthReady_) {
        ao_.clear();
        rays_.clear();
        raySource_.clear();
        terrainCloudCoverage_.clear();
    }
    if (!depthReady_ && !s.fxaa && !s.smaa) {
        output_.clear();
        return false;
    }
    if (!programs() || !output_.make(device_, width, height)) {
#ifdef FENB_DIAGNOSTICS
        static thread_local bool reported = false;
        if (!reported) {
            Log("Scene depth: post-processing shader or output allocation failed after capture.");
            reported = true;
        }
#endif
        depthReady_ = false;
        return false;
    }
    if (!depthReady_)
        return true;
    if (s.fog && skyBackdropReady_)
        for (UINT i=0,size=16;i<3;++i,size/=4)
            if(!skyMean_[i].make(device_,size,size,D3DFMT_A16B16G16R16F)) skyBackdropReady_=false;
    UINT scale = fieldScale(s), w = std::max(1u, width / scale), h = std::max(1u, height / scale);
    if (!s.ssao)
        ao_.clear();
    else if (!ao_.make(device_, w, h))
        return false;
    if (!s.sunRays) {
        rays_.clear();
        raySource_.clear();
    } else if (!rays_.make(device_, w, h, D3DFMT_A16B16G16R16F) ||
               !raySource_.make(device_, w, h, D3DFMT_A16B16G16R16F))
        return false;
    if (localLights(s) && (lights_ || emitters_) && !localField_.make(device_, w, h, D3DFMT_A16B16G16R16F))
        return false;
    return true;
}
bool SceneFX::pass(Target &t, IDirect3DPixelShader9 *ps, IDirect3DTexture9 *image, IDirect3DTexture9 *depth,
                   IDirect3DTexture9 *mask) {
    for (DWORD i = 0; i < 7; ++i)
        device_->SetTexture(i, nullptr);
    D3DVIEWPORT9 vp{0, 0, t.width, t.height, 0, 1};
    if (FAILED(device_->SetRenderTarget(0, t.surface)) || FAILED(device_->SetViewport(&vp)) ||
        FAILED(device_->SetPixelShader(ps)) || FAILED(device_->SetTexture(0, image)) ||
        FAILED(device_->SetTexture(1, depth)) || FAILED(device_->SetTexture(2, mask)))
        return false;
    if (ps == weatherDustPS_.p && FAILED(device_->SetTexture(3, cirrus_))) return false;
    if (ps == surfaceResolvePS_.p && fastFrame_ &&
        FAILED(device_->SetTexture(4,depth_.texture()))) return false;
    if (ps == shadowVisibilityPS_.p && previousMask_.texture.p &&
        FAILED(device_->SetTexture(4, previousMask_.texture))) return false;
    if (ps == surfacePS_.p && mirrorReady_ &&
        (FAILED(device_->SetTexture(3, mirrorColor_.texture)) ||
         FAILED(device_->SetTexture(4, mirrorPlane_.texture)))) return false;
    struct V {
        float x, y, z, w, u, v;
    };
    const V quad[] = {{-.5f, -.5f, 0, 1, 0, 0},
                      {t.width - .5f, -.5f, 0, 1, 1, 0},
                      {-.5f, t.height - .5f, 0, 1, 0, 1},
                      {t.width - .5f, t.height - .5f, 0, 1, 1, 1}};
    return SUCCEEDED(device_->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(V)));
}
bool SceneFX::antialias(IDirect3DTexture9 *input, IDirect3DSurface9 *target, const Settings &s) {
    if (s.smaa && smaa_.apply(input, target, output_.width, output_.height))
        return true;
    Target borrowed;
    borrowed.surface.p = target;
    target->AddRef();
    borrowed.width = output_.width;
    borrowed.height = output_.height;
    float step[] = {1.f / output_.width, 1.f / output_.height, 0, 0};
    // SMAA failure falls back to an exact copy, without applying grading twice.
    float control[] = {s.smaa ? 0.f : s.fxaaStrength, s.fxaaThreshold, 0, 0};
    device_->SetPixelShaderConstantF(0, step, 1);
    device_->SetPixelShaderConstantF(1, control, 1);
    return pass(borrowed, fxaaPS_, input);
}
IDirect3DTexture9 *SceneFX::process(IDirect3DTexture9 *input, const Settings &s, bool grassMask) {
    if (!fastFrame_ && surfaceCaptured_ && s.sceneQuality && s.surfaceReflections && s.surfaceStrength > 0)
        recoverScenery(false, s.surfaceDistance);
    if (!shadowFailed_ && s.shadowsActive() && s.shadowWorld && camera_) {
        if (!shadowFrame_ && (fastFrame_ || !shadowTerrain_.empty() || !shadowScenery_.empty())) setupShadows(s);
        if (!fastFrame_ && shadowFrame_) {
            finishShadowGroup();
            recoverShadowCasters();
        }
    }
    flushSurfaces(false,true);
    PointSampler localSampler(device_, 4);
    PointSampler aoSampler(device_, 2);
    PointSampler skySampler(device_, 5);
    if (!depthReady_ || !output_.texture.p)
        return input;
    const bool terrainCloudCoverageReady = s.fog && drawTerrainCloudCoverage();
    if(s.fog && skyBackdropReady_) {
        device_->SetTexture(7, skyEnvironment_);
        auto *source=skyBackdrop_.texture.p;
        for(UINT i=0;i<3;++i) {
            float step[]={1.f/(skyMean_[i].width*4),1.f/(skyMean_[i].height*4),i==0?1.f:0.f,
                          i==0 && skyEnvironment_.p ? 1.f : i==2 ? -1.f : 0.f};
            device_->SetPixelShaderConstantF(0,step,1);
            if(!pass(skyMean_[i],skyMeanPS_,source)){skyBackdropReady_=false;break;}
            source=skyMean_[i].texture.p;
        }
        device_->SetTexture(7, nullptr);
    }
    const float w = float(output_.width), h = float(output_.height);
    const float projectionOffset[] = {
        (viewport_.X + projection_._31 * viewport_.Width * .5f) / w,
        (viewport_.Y - projection_._32 * viewport_.Height * .5f) / h, 0, 0};
    device_->SetPixelShaderConstantF(64, projectionOffset, 1);
    float c[20][4]{};
    c[0][0] = projection_._11;
    c[0][1] = projection_._22;
    c[0][2] = projection_._33;
    c[0][3] = projection_._43;
    c[1][0] = viewport_.X / w;
    c[1][1] = viewport_.Y / h;
    c[1][2] = viewport_.Width / w;
    c[1][3] = viewport_.Height / h;
    c[2][0] = 1 / w;
    c[2][1] = 1 / h;
    c[2][2] = s.aoGrassStrength;
    c[2][3] = grassMask;
    c[3][0] = s.aoStrength;
    c[3][1] = s.aoRadius;
    c[3][2] = s.aoBias;
    c[3][3] = s.aoDistance;
    c[4][0] = s.fogDensity;
    c[4][1] = s.fogStart;
    c[4][2] = s.fogHeight;
    c[4][3] = s.fogFalloff;
    c[5][0] = s.fogR;
    c[5][1] = s.fogG;
    c[5][2] = s.fogB;
    c[5][3] = dynamicSky_ ? 1.f : 0.f;
    c[6][0] = s.focusDistance;
    c[6][1] = s.focusRange;
    c[6][2] = s.dofRadius;
    c[6][3] = s.dofNear;
    c[7][0] = s.ssao;
    c[7][1] = s.fog;
    c[7][2] = s.dof;
    float dir[] = {-sun_.Direction.x, -sun_.Direction.y, -sun_.Direction.z};
    applySkySun(dir);
    float viewSun[3]{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            viewSun[i] += dir[j] * view_.m[j][i];
    if (sunValid_ && dir[1] > 0 && viewSun[2] > .05f) {
        c[8][0] = ((viewSun[0] * projection_._11 / viewSun[2] + projection_._31) * .5f + .5f) * c[1][2] + c[1][0];
        c[8][1] = (-(viewSun[1] * projection_._22 / viewSun[2] + projection_._32) * .5f + .5f) * c[1][3] + c[1][1];
        c[8][2] = Daylight(sun_.Diffuse);
        sunOnScreen_ = c[8][2] > .01f && c[8][0] >= c[1][0] && c[8][0] <= c[1][0] + c[1][2] &&
                       c[8][1] >= c[1][1] && c[8][1] <= c[1][1] + c[1][3];
    }
    c[8][3] = s.rayStrength;
    // Both ray passes contribute exactly zero when either shader multiplier is zero.
    // A sun outside the viewport can still contribute while it is in front of the camera.
    const bool renderRays = s.sunRays && c[8][2] != 0 && c[8][3] != 0;
    c[7][3] = renderRays;
    c[9][0] = s.rayLength;
    c[9][1] = s.rayDecay;
    c[9][3] = s.sceneQuality && !fastFrame_ ? 64.f : 48.f;
    c[9][2] = std::pow(s.rayDecay, 24.f / c[9][3]);
    if (sunValid_)
        memcpy(c[10], &sun_.Diffuse, 16);
    memcpy(c[11], eye_, 16);
    memcpy(c[12], &view_, 64);
    memcpy(c[16], illumination_, 16);
    c[16][3]=1.f/std::max(.12f,.2126f*c[16][0]+.7152f*c[16][1]+.0722f*c[16][2]);
    float fogBackdrop[] = {skyBackdropReady_ ? 1.f : 0.f, terrainCloudSeen_ ? 1.f - skyCycleBlend_ : 0.f,
                           terrainCloudCoverageReady ? 1.f : 0.f,
                           ClearDayStrength(s, sunValid_ ? Daylight(sun_.Diffuse) : 1.f)};
    device_->SetPixelShaderConstantF(53, fogBackdrop, 1);
    device_->SetPixelShaderConstantF(54, nativeFog_, 1);
    device_->SetPixelShaderConstantF(55, nativeFogColor_, 1);
    c[17][0] = ao_.width ? 1.f / ao_.width : 0;
    c[17][1] = ao_.height ? 1.f / ao_.height : 0;
    c[18][0] = s.sceneQuality ? (fastFrame_ ? 12 : 16) : 8;
    c[18][2] = float(fieldScale(s))/w;
    c[18][3] = float(fieldScale(s))/h;
    c[17][2] = localField_.width ? 1.f / localField_.width : 0;
    c[17][3] = localField_.height ? 1.f / localField_.height : 0;
    c[19][0] = localLights(s) ? float(lights_) : 0;
    c[19][1] = s.localStrength * lampWeight_;
    c[19][2] = s.localRange;
    if (activeCount_)
        reduceEmitters(s);
    c[18][1] = emitters_ ? float(activeCount_) : 0.f;
    c[19][3] = localLights(s) && (lights_ || emitters_) && localField_.texture.p ? 1.f : 0.f;
    device_->SetPixelShaderConstantF(0, c[0], 20);
    float depthPrecision[]={depth_.quantum(),(s.surfaceReflections || s.puddles) && surfaceCaptured_?1.f:0.f,
                            depth_.quantum()/std::max(.000001f,std::abs(projection_._43)),
                            (std::abs(eye_[0])+std::abs(eye_[1])+std::abs(eye_[2]))*
                                (32*std::numeric_limits<float>::epsilon())};
    device_->SetPixelShaderConstantF(60,depthPrecision,1);
    if (surfaceCaptured_ && ((s.surfaceReflections && s.surfaceStrength > 0) || s.puddles) &&
        (surfacePS_.p || SUCCEEDED(device_->CreatePixelShader(ShaderSurfaceReflectionPS, surfacePS_.out()))) &&
        (surfaceResolvePS_.p || SUCCEEDED(device_->CreatePixelShader(ShaderSurfaceResolvePS, surfaceResolvePS_.out()))) &&
        surfaceOutput_.make(device_, output_.width, output_.height)) {
        float control[] = {fastFrame_ && s.sceneQuality ? -1.f : mirrorReady_ ? (pairedMirror_ ? 2.f : 1.f) : 0.f, 38.f * viewport_.Height / 1080.f, s.surfaceDistance,
                           fastFrame_ ? 16.f : s.sceneQuality ? 40.f : 24.f};
        device_->SetPixelShaderConstantF(56, control, 1);
        const float weather[]={float(GetTickCount64()%60000)*.001f,s.puddles?puddleRain_:0.f,s.puddleRipples,0};
        device_->SetPixelShaderConstantF(63,weather,1);
        float light[]={viewSun[0],viewSun[1],viewSun[2],sunValid_ && dir[1]>0 ? Daylight(sun_.Diffuse) : 0.f};
        // Native sky draws can be culled at steep camera angles. Keep the
        // low-frequency paving response independent of those draw calls.
        const auto palette=sky_cycle::sample(skyMinutes_,ClearDayStrength(s,1.f));
        device_->SetPixelShaderConstantF(82,palette.rows[0],2);
        float environment[]={skyEnvironment_.p?1.f:0.f,flaris_?1.f:0.f,s.sky?s.skyStars:0.f,palette.rows[0][3]};
        device_->SetPixelShaderConstantF(57,light,1);
        device_->SetPixelShaderConstantF(58,environment,1);
        device_->SetTexture(7,skyEnvironment_);
        PointSampler maskSampler(device_, 2);
        // Only the reflection is low frequency. Keep the receiver, its mask
        // and the composite at the real viewport resolution.
        const bool reduced = fastFrame_ && surfaceTrace_.make(device_, (output_.width+1)/2, (output_.height+1)/2);
        auto &trace = reduced ? surfaceTrace_ : output_;
        if (pass(trace, surfacePS_, input, depth_.texture(), surfaceMask_.texture) &&
            pass(surfaceOutput_, surfaceResolvePS_, trace.texture, input, surfaceMask_.texture)) {
#ifdef FENB_DIAGNOSTICS
            if(probe_)probe_->surface(input,surfaceMask_.texture,depth_.texture(),surfaceOutput_.surface);
#endif
            input = surfaceOutput_.texture;
            if (s.puddles && puddleRain_>0 && s.puddleRipples>0 &&
                (puddleRipplePS_.p || SUCCEEDED(device_->CreatePixelShader(ShaderPuddleRipplePS,puddleRipplePS_.out()))) &&
                pass(output_,puddleRipplePS_,input,depth_.texture(),surfaceMask_.texture)) {
                output_.swap(surfaceOutput_);
                input=surfaceOutput_.texture;
            }
        }
        device_->SetTexture(7,nullptr);
    }
    auto *beforeShadows = input;
    input = shadeWorld(input, s);
    device_->SetPixelShaderConstantF(20, positions_[0], 8);
    device_->SetPixelShaderConstantF(28, colors_[0], 8);
    device_->SetPixelShaderConstantF(36, attenuation_[0], 8);
    if (c[19][3] > .5f) {
        const float originToEye[]={sourceOrigin_[0]-eye_[0],sourceOrigin_[1]-eye_[1],
                                   sourceOrigin_[2]-eye_[2],float(bulbCount_)};
        device_->SetPixelShaderConstantF(52,originToEye,1);
        if (activeCount_) device_->SetPixelShaderConstantF(116,activeSources_[0],activeCount_);
        if (bulbCount_) device_->SetPixelShaderConstantF(148,postBulbs_[0],bulbCount_);
        PointSampler sourcePositions(device_, 2), sourceColors(device_, 3);
        // Camera occlusion of the bulb does not imply occlusion from every receiver.
        // No sparse screen-space shadow test: it creates displaced copies of character silhouettes.
        for (DWORD i = 0; i < 5; ++i)
            device_->SetTexture(i, nullptr);
        D3DVIEWPORT9 vp{0, 0, localField_.width, localField_.height, 0, 1};
        device_->SetRenderTarget(0, localField_.surface);
        device_->SetViewport(&vp);
        device_->SetPixelShader(localPS_);
        device_->SetTexture(1, depth_.texture());
        device_->SetTexture(2, emitterPosition_[3].texture);
        device_->SetTexture(3, emitterColor_[3].texture);
        PointSampler receivers(device_,5);
        device_->SetTexture(5,depthPrecision[1]>.5f?surfaceMask_.texture.p:nullptr);
        struct V {
            float x, y, z, w, u, v;
        };
        const float lw = float(vp.Width), lh = float(vp.Height);
        const V q[] = {{-.5f, -.5f, 0, 1, 0, 0},
                       {lw - .5f, -.5f, 0, 1, 1, 0},
                       {-.5f, lh - .5f, 0, 1, 0, 1},
                       {lw - .5f, lh - .5f, 0, 1, 1, 1}};
        if (FAILED(device_->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V))))
            c[19][3] = 0;
        device_->SetPixelShaderConstantF(19, c[19], 1);
    }
    if (s.ssao && !pass(ao_, aoPS_, input, depth_.texture()))
        return input;
    if (s.sunRays) {
        for (DWORD sampler : {0u, 3u}) {
            device_->SetSamplerState(sampler, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
            device_->SetSamplerState(sampler, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        }
    }
    if (renderRays) {
        if (!pass(raySource_, raySourcePS_, input, depth_.texture()) ||
            !pass(rays_, rayPS_, raySource_.texture))
            return input;
    }
    for (DWORD i = 0; i < 5; ++i)
        device_->SetTexture(i, nullptr);
    D3DVIEWPORT9 vp{0, 0, output_.width, output_.height, 0, 1};
    device_->SetRenderTarget(0, output_.surface);
    device_->SetViewport(&vp);
    device_->SetPixelShader(compositePS_);
    // Evaluate equipment at scene resolution. Skip the grass taps outside the
    // depth interval reached by any glow, including the depth filter margin.
    const bool relight = c[19][3] > .5f;
    float glowBounds[] = {float(glows_), 10000.f, 0, 0};
    if (glows_) {
        for (unsigned i=0; i<glows_; ++i) {
            const float reach=1.f/glowPositions_[i][3]+1.1f;
            glowBounds[1]=std::min(glowBounds[1],glowPositions_[i][2]-reach);
            glowBounds[2]=std::max(glowBounds[2],glowPositions_[i][2]+reach);
        }
        device_->SetPixelShaderConstantF(66, glowPositions_[0], glows_);
        device_->SetPixelShaderConstantF(74, glowColors_[0], glows_);
    }
    device_->SetPixelShaderConstantF(65, glowBounds, 1);
    device_->SetTexture(0, input);
    device_->SetTexture(1, depth_.texture());
    device_->SetTexture(2, ao_.texture);
    device_->SetTexture(3, renderRays ? rays_.texture.p : nullptr);
    device_->SetTexture(4, c[19][3] > .5f ? localField_.texture.p : nullptr);
    device_->SetTexture(5, skyBackdropReady_ ? skyBackdrop_.texture.p : nullptr);
    device_->SetTexture(6, skyBackdropReady_ ? skyMean_[2].texture.p : nullptr);
    device_->SetTexture(9, relight ? beforeShadows : nullptr);
    device_->SetTexture(7, terrainCloudCoverageReady ? terrainCloudCoverage_.texture.p : nullptr);
    struct V {
        float x, y, z, w, u, v;
    };
    const V quad[] = {{-.5f, -.5f, 0, 1, 0, 0},
                      {w - .5f, -.5f, 0, 1, 1, 0},
                      {-.5f, h - .5f, 0, 1, 0, 1},
                      {w - .5f, h - .5f, 0, 1, 1, 1}};
    if (FAILED(device_->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(V))))
        return input;
    if (relight) device_->SetTexture(9, nullptr);
    auto *resolved = output_.texture.p;
    if (s.dof && s.dofRadius > 0) {
        // Reuse the consumed world snapshot as the DoF output. No additional full-size target.
        Target borrowed;
        borrowed.width = output_.width;
        borrowed.height = output_.height;
        if (SUCCEEDED(input->GetSurfaceLevel(0, borrowed.surface.out())) &&
            pass(borrowed, dofPS_, output_.texture, depth_.texture()))
            resolved = input;
    }
    if (weatherSeen_ && s.weatherEnabled() && weatherPrograms()) {
        // Leave the native draw intact until a complete frame has usable depth and shaders.
        weatherReady_ = SUCCEEDED(device_->SetVertexShaderConstantF(0, c[0], 16)) &&
                        SUCCEEDED(device_->SetVertexShaderConstantF(64, projectionOffset, 1));
        if (weatherReady_)
            return drawWeather(resolved, resolved == input ? output_.texture.p : input, s);
    }
    return resolved;
}

#include "weather_fx.inc"
bool SceneFX::worldOverlay() {
    // The captured focus-arrow pass is native UI despite using world coordinates.
    // Its zero material alpha can hide color while still writing scene depth.
    DWORD blend=0, src=0, dst=0, test=0, write=0;
    if (FAILED(device_->GetRenderState(D3DRS_ALPHABLENDENABLE,&blend)) || !blend ||
        FAILED(device_->GetRenderState(D3DRS_SRCBLEND,&src)) || src!=D3DBLEND_SRCALPHA ||
        FAILED(device_->GetRenderState(D3DRS_DESTBLEND,&dst)) || dst!=D3DBLEND_INVSRCALPHA ||
        FAILED(device_->GetRenderState(D3DRS_ALPHATESTENABLE,&test)) || !test ||
        FAILED(device_->GetRenderState(D3DRS_ZWRITEENABLE,&write)) || !write)
        return false;
    Com<IDirect3DPixelShader9> ps;
    Com<IDirect3DBaseTexture9> base;
    if (FAILED(device_->GetPixelShader(ps.out())) || ps.p ||
        FAILED(device_->GetTexture(0,base.out())) || !base.p || base->GetType()!=D3DRTYPE_TEXTURE)
        return false;
    auto *texture=static_cast<IDirect3DTexture9 *>(base.p);
    emissive(texture);
    DWORD tag=0, size=4;
    return SUCCEEDED(texture->GetPrivateData(EmitterTag,&tag,&size)) && size==4 && (tag&16);
}
bool SceneFX::emissive(IDirect3DTexture9 *texture) {
    DWORD tag = 0, size = 4;
    if (SUCCEEDED(texture->GetPrivateData(EmitterTag, &tag, &size)) && size == 4)
        return (tag & 1) != 0;
    D3DSURFACE_DESC d{};
    if (FAILED(texture->GetLevelDesc(0, &d)) || d.Pool != D3DPOOL_MANAGED || d.Usage)
        return false;
    if (d.Format != D3DFMT_DXT1 && d.Format != D3DFMT_DXT3 && d.Format != D3DFMT_DXT5 &&
        d.Format != D3DFMT_A8R8G8B8) {
        tag = 4;
        texture->SetPrivateData(EmitterTag, &tag, 4, 0);
        return false;
    }
    if (!hash_)
        BCryptOpenAlgorithmProvider(&hash_, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    D3DLOCKED_RECT lock{};
    if (!hash_ || FAILED(texture->LockRect(0, &lock, nullptr, D3DLOCK_READONLY)))
        return false;
    BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = BCryptCreateHash(hash_, &h, nullptr, 0, nullptr, 0, 0) >= 0;
    UINT rows = d.Format == D3DFMT_A8R8G8B8 ? d.Height : (d.Height + 3) / 4;
    UINT bytes =
        d.Format == D3DFMT_A8R8G8B8 ? d.Width * 4 : ((d.Width + 3) / 4) * (d.Format == D3DFMT_DXT1 ? 8 : 16);
    for (UINT y = 0; ok && y < rows; ++y)
        ok = BCryptHashData(h, (PUCHAR)lock.pBits + y * lock.Pitch, bytes, 0) >= 0;
    unsigned char digest[32]{};
    ok = ok && BCryptFinishHash(h, digest, 32, 0) >= 0;
    if (h)
        BCryptDestroyHash(h);
    texture->UnlockRect(0);
    if (!ok)
        return false;
    tag = 0;
    for (auto &known : EmitterHashes)
        if (!memcmp(digest, known.hash, 32))
            tag |= 1 | (known.persistent ? 256 : 0) | (known.mask ? 32768 : 0) | (DWORD(known.fixture) << 16);
    for (auto &known : FoliageHashes)
        if (!memcmp(digest, known, 32))
            tag |= 2;
    for (const auto &known : MaterialIdentities)
        if (known.kind==7 && !memcmp(digest, known.hash, 32))
            tag |= 1024;
    for (const auto &known : GrassIdentities)
        if (!memcmp(digest, known.hash, 32))
            tag |= known.dryBranches ? DryBushTag :
                   known.kind == 2 || known.kind == 5 ? 1024 : known.kind == 1 ? 2048 : known.kind == 3 ? 4096 : 0;
    for (auto &known : SunIdentities)
        if (!memcmp(digest, known.hash, 32))
            tag |= known.disc ? 128 : 8;
    for (auto &known : OverlayHashes)
        if (!memcmp(digest, known, 32))
            tag |= 16;
    for (const auto &known : SurfaceIdentities)
        if (!memcmp(digest, known.hash, 32)) {
            tag |= known.kind == 4 ? (8192 | 32) : known.kind == 5 ? (16384 | 32) :
                   known.kind == 1 ? 32 : known.kind == 3 ? 512 : 64;
            // SeasonFX can switch the visible paving without changing the source texture.
            // Keep its catalog index so the cached tag works for either season.
            if (known.kind == 5)
                tag |= DWORD(&known - SurfaceIdentities) << 16;
            else
                tag |= (DWORD(known.reflectance)<<16) | (DWORD(known.roughness)<<24);
            break;
        }
    if (!tag)
        tag = 4;
    texture->SetPrivateData(EmitterTag, &tag, 4, 0);
    return (tag & 1) != 0;
}
void SceneFX::beginFlare(const Settings &s) {
    const bool overcast = s.snowOvercast;
    if ((!s.sky && !overcast) || skyState_)
        return;
    DWORD z = 1, write = 1, blend = 0, src = 0, dst = 0, fvf = 0;
    device_->GetFVF(&fvf);
    if (fvf != 0x142)
        return;
    device_->GetRenderState(D3DRS_ZENABLE, &z);
    device_->GetRenderState(D3DRS_ZWRITEENABLE, &write);
    device_->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    device_->GetRenderState(D3DRS_SRCBLEND, &src);
    device_->GetRenderState(D3DRS_DESTBLEND, &dst);
    if (write || !blend || (src != D3DBLEND_SRCALPHA && src != D3DBLEND_ONE) ||
        (dst != D3DBLEND_INVSRCALPHA && dst != D3DBLEND_ONE))
        return;
    Com<IDirect3DBaseTexture9> base;
    Com<IDirect3DPixelShader9> ps;
    device_->GetPixelShader(ps.out());
    if (ps.p || FAILED(device_->GetTexture(0, base.out())) || !base.p || base->GetType() != D3DRTYPE_TEXTURE)
        return;
    auto *texture = static_cast<IDirect3DTexture9 *>(base.p);
    emissive(texture);
    DWORD tag = 0, size = 4;
    if (FAILED(texture->GetPrivateData(EmitterTag, &tag, &size)) || !(tag & (8|128)) || !programs())
        return;
    const bool disc=(tag&128)!=0;
    if ((!disc && z) || (disc && s.sunHalo<=0 && !overcast && !dynamicSky_)) return;
    D3DMATRIX matrices[3]{};
    if (FAILED(device_->GetTransform(D3DTS_WORLD, &matrices[0])) ||
        FAILED(device_->GetTransform(D3DTS_VIEW, &matrices[1])) ||
        FAILED(device_->GetTransform(D3DTS_PROJECTION, &matrices[2])))
        return;
    auto guard = std::make_unique<StateGuard>(device_);
    if (!guard->valid())
        return;
    performance::EffectReads::invalidate();
    skyState_ = std::move(guard);
    if (overcast || (disc && dynamicSky_)) {
        device_->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
        device_->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
        return;
    }
    // A real sun disc gets a bright core; screen-centred lens ghosts remain subtle.
    // Never turn every native lens element into a second visible sun.
    float control[] = {disc ? s.sunHalo : s.sunHalo * .12f, disc ? 1.f : 0.f, 0, 0};
    float layout[] = {0, 0, 0, 0};
    device_->SetVertexShader(skyVS_);
    device_->SetVertexShaderConstantF(0, &matrices[0].m[0][0], 12);
    device_->SetVertexShaderConstantF(16, layout, 1);
    device_->SetPixelShaderConstantF(0, control, 1);
    device_->SetRenderState(D3DRS_FOGENABLE, FALSE);
    if(disc) {
        device_->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
        device_->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_ONE);
        device_->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);
    }
    device_->SetPixelShader(flarePS_);
}
void SceneFX::beginGrassDepth(const Settings &s) {
    const performance::EffectReads::Input inputState(device_);
    if ((!s.ssao && !s.grass) || !camera_ || grassDepthActive_)
        return;
    DWORD z=0, write=0, blend=0, src=0, dst=0, fvf=0;
    if (FAILED(inputState.GetFVF(&fvf)) || (fvf!=0x112 && fvf!=0x102 && fvf!=0x142 && fvf!=0x212) ||
        FAILED(inputState.GetRenderState(D3DRS_ZENABLE,&z)) || !z ||
        FAILED(inputState.GetRenderState(D3DRS_ZWRITEENABLE,&write)) || !write ||
        FAILED(inputState.GetRenderState(D3DRS_ALPHABLENDENABLE,&blend)) || !blend ||
        FAILED(inputState.GetRenderState(D3DRS_SRCBLEND,&src)) || src!=D3DBLEND_SRCALPHA ||
        FAILED(inputState.GetRenderState(D3DRS_DESTBLEND,&dst)) || dst!=D3DBLEND_INVSRCALPHA)
        return;
    Com<IDirect3DVertexShader9> vs;
    Com<IDirect3DPixelShader9> ps;
    Com<IDirect3DBaseTexture9> base;
    if (FAILED(inputState.GetVertexShader(vs.out())) || vs.p ||
        FAILED(inputState.GetPixelShader(ps.out())) || ps.p ||
        FAILED(device_->GetTexture(0,base.out())) || !base.p || base->GetType()!=D3DRTYPE_TEXTURE)
        return;
    auto *texture=static_cast<IDirect3DTexture9 *>(base.p);
    emissive(texture);
    DWORD tag=0, size=4;
    if (FAILED(texture->GetPrivateData(EmitterTag,&tag,&size)) || size!=4 || !(tag&1024))
        return;
    if (FAILED(inputState.GetRenderState(D3DRS_ALPHATESTENABLE,&grassAlphaTest_)) ||
        FAILED(inputState.GetRenderState(D3DRS_ALPHAFUNC,&grassAlphaFunc_)) ||
        FAILED(inputState.GetRenderState(D3DRS_ALPHAREF,&grassAlphaRef_)))
        return;
    // Keep native depth writes for every visible fragment: later terrain draws
    // and intersecting grass cards depend on them at changing camera angles.
    // Only replace a test that admits every alpha value. Stricter native tests
    // retain their original cutoff and comparison, including unusual modes.
    if (grassAlphaTest_ && grassAlphaFunc_!=D3DCMP_ALWAYS &&
        !(grassAlphaFunc_==D3DCMP_GREATEREQUAL && grassAlphaRef_==0))
        return;
    performance::EffectReads::invalidate();
    grassDepthActive_=true;
    if (FAILED(device_->SetRenderState(D3DRS_ALPHATESTENABLE,TRUE)) ||
        FAILED(device_->SetRenderState(D3DRS_ALPHAFUNC,D3DCMP_GREATER)) ||
        FAILED(device_->SetRenderState(D3DRS_ALPHAREF,0)))
        endGrassDepth();
}
void SceneFX::beginFoliage(const Settings &s, IDirect3DTexture9 *nativeTexture) {
    if ((s.nightFoliage <= 0 && !s.lightingBalance) || !camera_ || !sunValid_ || foliageActive_ || skyState_)
        return;
    float night = std::clamp(1 - LightLuminance(sun_.Diffuse) / .55f, 0.f, 1.f);
    if (night <= 0)
        return;
    DWORD lit = 0, fvf = 0;
    device_->GetRenderState(D3DRS_LIGHTING, &lit);
    device_->GetFVF(&fvf);
    if (!lit || fvf != 0x112)
        return;
    DWORD write = 0, blend = 0;
    device_->GetRenderState(D3DRS_ZWRITEENABLE, &write);
    device_->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    Com<IDirect3DPixelShader9> ps;
    device_->GetPixelShader(ps.out());
    if (ps.p)
        return;
    Com<IDirect3DBaseTexture9> base;
    if (!nativeTexture) {
        if (FAILED(device_->GetTexture(0, base.out())) || !base.p || base->GetType() != D3DRTYPE_TEXTURE)
            return;
        nativeTexture = static_cast<IDirect3DTexture9 *>(base.p);
    }
    emissive(nativeTexture);
    DWORD tag = 0, size = 4;
    nativeTexture->GetPrivateData(EmitterTag, &tag, &size);
    if (tag == DryBushTag) {
        // The desert shrub uses intersecting cards with near-white specular
        // reflectance and zero shininess. Suppress the bright faces at night
        // without lifting the whole cutout with the general prop fill.
        if (FAILED(device_->GetMaterial(&originalMaterial_)) ||
            FAILED(device_->GetRenderState(D3DRS_AMBIENT, &originalAmbient_))) return;
        auto material=originalMaterial_;
        auto scale=[](D3DCOLORVALUE &c, float k) { c.r*=k; c.g*=k; c.b*=k; };
        scale(material.Specular,1.f-night);
        scale(material.Diffuse,1.f-.60f*night);
        scale(material.Ambient,1.f-.18f*night);
        foliageActive_=SUCCEEDED(device_->SetMaterial(&material));
        return;
    }
    float fill = (tag & 2) ? s.nightFoliage * .25f : 0.f;
    // Common opaque fixed-function props and weapons receive bounded ambient illumination
    // before texture shading. Skinned/programmed paths are covered by the shared tone balance.
    if (s.lightingBalance && write && !blend)
        fill = std::max(fill, s.lightingBalanceStrength * .12f);
    if (fill <= 0)
        return;
    DWORD ambient = 0;
    device_->GetRenderState(D3DRS_AMBIENT, &ambient);
    DWORD brighter = 0;
    for (int i = 0; i < 3; ++i) {
        int value = int((ambient >> (16 - i * 8)) & 255);
        value = std::max(value, std::min(90, value + int(255 * fill * night)));
        brighter |= DWORD(value) << (16 - i * 8);
    }
    D3DMATERIAL9 material{};
    if (FAILED(device_->GetMaterial(&material)))
        return;
    originalMaterial_ = material;
    originalAmbient_ = ambient;
    material.Ambient.r = std::max(.5f, material.Ambient.r);
    material.Ambient.g = std::max(.5f, material.Ambient.g);
    material.Ambient.b = std::max(.5f, material.Ambient.b);
    device_->SetMaterial(&material);
    device_->SetRenderState(D3DRS_AMBIENT, brighter);
    foliageActive_ = true;
}
void SceneFX::releaseMirror() {
    pavingScenery_.clear();
    mirrorDraws_.clear();
    mirrorDepth_.out();
    mirrorPlane_.clear();
    mirrorColor_.clear();
    mirrorReady_ = false;
}

void SceneFX::clearRiverScenery() {
    riverScenery_.clear();
    riverBanks_.clear();
    retainedLayers_ = 0;
}

void SceneFX::releaseRiver(bool discardScenery) {
    if (discardScenery) {
        clearRiverScenery();
        dryFrames_ = 0;
    }
    riverDraws_.clear();
    riverLevelInitialized_ = false;
    riverBlocks_.clear();
    riverLevel_.clear();
    riverSamples_.clear();
    sampleDepth_.out();
    riverColor_.clear();
    riverDepth_.out();
    riverReady_ = riverSeen_ = levelWritten_ = riverCapture_ = false;
}

bool SceneFX::writeRiverLevel(const ParticleDraw &call, const D3DMATRIX (&matrices)[3], IDirect3DTexture9 *depth) {
    constexpr UINT w = 64, h = 48;
    if (!call.primitives || !riverSamples_.make(device_, w, h, D3DFMT_A32B32G32R32F) ||
        (!sampleDepth_.p && FAILED(device_->CreateDepthStencilSurface(
            w, h, D3DFMT_D16, D3DMULTISAMPLE_NONE, 0, FALSE, sampleDepth_.out(), nullptr))) ||
        (!levelVS_.p && FAILED(device_->CreateVertexShader(ShaderRiverLevelVS, levelVS_.out()))) ||
        (!levelPS_.p && FAILED(device_->CreatePixelShader(ShaderRiverLevelPS, levelPS_.out())))) return false;
    StateGuard guard(device_);
    D3DVIEWPORT9 vp{};
    if (!guard.valid() || FAILED(device_->GetViewport(&vp))) return false;
    guard.isolateTargets();
    const auto &p = matrices[2];
    float params[3][4] = {{p._11,p._22,p._33,p._43}};
    if (depth) {
        D3DSURFACE_DESC info{};
        if (FAILED(depth->GetLevelDesc(0, &info))) return false;
        params[1][0] = float(vp.X) / info.Width;
        params[1][1] = float(vp.Y) / info.Height;
        params[1][2] = float(vp.Width) / info.Width;
        params[1][3] = float(vp.Height) / info.Height;
        // Z() snaps to the depth buffer's pixel centres using Texel.xy.
        params[2][0] = 1.f / info.Width;
        params[2][1] = 1.f / info.Height;
    }
    PointSampler point(device_, 1);
    if (FAILED(device_->SetRenderTarget(0, riverSamples_.surface)) ||
        FAILED(device_->SetDepthStencilSurface(sampleDepth_)) ||
        FAILED(device_->SetVertexShader(levelVS_)) || FAILED(device_->SetPixelShader(levelPS_)) ||
        FAILED(device_->SetTexture(1, depth)) || FAILED(device_->SetPixelShaderConstantF(0, params[0], 3)) ||
        FAILED(device_->SetVertexShaderConstantF(0, &matrices[0].m[0][0], 12))) return false;
    for (auto key : {D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE, D3DRS_FOGENABLE, D3DRS_STENCILENABLE,
                     D3DRS_CLIPPLANEENABLE, D3DRS_SCISSORTESTENABLE, D3DRS_DEPTHBIAS, D3DRS_SLOPESCALEDEPTHBIAS})
        device_->SetRenderState(key, 0);
    device_->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    device_->SetRenderState(D3DRS_ZENABLE, TRUE);
    device_->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    device_->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    device_->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
    device_->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xffffffff);
    if (!levelWritten_ && FAILED(device_->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1, 0)))
        return false;
    if (call.indices)
        return SUCCEEDED(device_->DrawIndexedPrimitiveUP(call.type, call.minVertex, call.vertices, call.primitives,
                                                        call.indices, call.indexFormat, call.data, call.stride));
    if (call.data)
        return SUCCEEDED(device_->DrawPrimitiveUP(call.type, call.primitives, call.data, call.stride));
    const auto &b = call.buffered;
    if (b.indexed)
        return SUCCEEDED(device_->DrawIndexedPrimitive(b.type, b.baseVertex, b.minVertex, b.vertices, b.first, b.primitives));
    return SUCCEEDED(device_->DrawPrimitive(b.type, b.first, b.primitives));
}

void SceneFX::finishRiver(const ParticleDraw &call, const D3DMATRIX (&matrices)[3], IDirect3DTexture9 *depth) {
    if (!riverSeen_) {
        riverSeen_ = true;
        if (riverCapture_ && !riverFailed_) {
            recoverBanks();
            recoverScenery(true, 320.f);
        }
        flushSurfaces();
    }
    if (!fastFrame_ && writeRiverLevel(call, matrices, depth)) levelWritten_ = true;
}

// A native frustum cut can remove a whole rigid object while its reflection
// still lies on screen. Keep only repeatable placements, never reflected pixels.
void SceneFX::locateScenery(const Settings &s) {
    const unsigned style = s.flarisSummer | (s.trees << 1) | (s.treeBark << 2) |
                           (s.treeFoliage << 3) | (s.treeAlternativeStyle << 4) |
                           (s.treeWinterFoliage << 5) | (s.winterGround << 6) | (s.winterProps << 7);
    if (!sceneryLocated_ || style != sceneryStyle_ ||
        std::abs(eye_[0]-sceneryOrigin_[0]) > 48 || std::abs(eye_[1]-sceneryOrigin_[1]) > 48 ||
        std::abs(eye_[2]-sceneryOrigin_[2]) > 48) {
        clearRiverScenery();
        pavingScenery_.clear();
        clearShadowScenery();
        std::copy_n(eye_,3,sceneryOrigin_);
        sceneryLocated_ = true;
        sceneryStyle_ = style;
    }
    if (!s.shadowsActive() || !s.shadowWorld) clearShadowScenery();
    if (!s.waterV2 || s.iceWater) clearRiverScenery();
    if (!s.sceneQuality || !s.surfaceReflections || s.surfaceStrength <= 0) pavingScenery_.clear();
}

namespace {
uint64_t SceneryStamp(IDirect3DResource9 *resource, bool create) {
    if (!resource) return 0;
    uint64_t stamp = 0;
    DWORD size = sizeof(stamp);
    if (SUCCEEDED(resource->GetPrivateData(SceneryTag, &stamp, &size))) return stamp;
    if (!create) return 0;
    static std::atomic<uint64_t> next{1};
    stamp = next.fetch_add(1, std::memory_order_relaxed);
    return SUCCEEDED(resource->SetPrivateData(SceneryTag, &stamp, sizeof(stamp), 0)) ? stamp : 0;
}
}

template<class T> void SceneFX::rememberScenery(Scenery<T> &cache, const std::shared_ptr<T> &mesh, size_t limit) {
    const auto &m = *mesh;
    const auto &draw = m.draw;
    // Multiple placements and submeshes share a single VB in the client.
    uint64_t key = 14695981039346656037ull;
    auto mix = [&](unsigned value) { key = (key ^ value) * 1099511628211ull; };
    mix(uintptr_t(m.vertices.p)); mix(uintptr_t(m.indices.p));
    mix(m.offset); mix(m.stride); mix(draw.type); mix(draw.first); mix(draw.primitives);
    mix(draw.minVertex); mix(draw.vertices); mix(draw.baseVertex);
    for (const auto &row : m.world.m)
        for (float v : row) mix(std::bit_cast<unsigned>(v));
    auto it = cache.find(key);
    if (it == cache.end()) {
        if (cache.size() >= limit) return;
        D3DVERTEXBUFFER_DESC vb{};
        D3DINDEXBUFFER_DESC ib{};
        if (FAILED(m.vertices->GetDesc(&vb)) || (m.indices.p && FAILED(m.indices->GetDesc(&ib))) ||
            ((vb.Usage | ib.Usage) & D3DUSAGE_DYNAMIC)) return;
        it = cache.try_emplace(key).first;
    }
    auto &item = it->second;
    if (!item.mesh || item.mesh->art.p != m.art.p || item.mesh->vertices.p != m.vertices.p ||
        item.mesh->indices.p != m.indices.p || memcmp(&item.mesh->world,&m.world,sizeof(m.world))) {
        item.stable = false;
    } else if (item.frame != sceneryFrame_) {
        // A moving prop must not leave a trail. Verify consecutive frames,
        // including resource revisions, before admitting a placement.
        item.stable = (item.stable || item.frame+1 == sceneryFrame_) &&
                      item.stamps[0] == SceneryStamp(m.vertices,false) &&
                      item.stamps[1] == SceneryStamp(m.indices,false) &&
                      item.stamps[2] == SceneryStamp(m.art,false);
    }
    if (!item.stable) {
        item.stamps[0] = SceneryStamp(m.vertices,true);
        item.stamps[1] = SceneryStamp(m.indices,true);
        item.stamps[2] = SceneryStamp(m.art,true);
        if (!item.stamps[0] || (m.indices.p && !item.stamps[1]) || !item.stamps[2]) {
            cache.erase(it);
            return;
        }
    }
    item.mesh = mesh;
    item.frame = sceneryFrame_;
}

template<class T> bool SceneFX::reusable(const StaticMesh<T> &item) const {
    if (!item.stable) return false;
    const auto &m = *item.mesh;
    // An omitted object in the middle of the view may have been removed.
    const float dx=m.world._41-eye_[0], dy=m.world._42-eye_[1], dz=m.world._43-eye_[2];
    const float z=dx*view_._13+dy*view_._23+dz*view_._33;
    const float x=(dx*view_._11+dy*view_._21+dz*view_._31)*projection_._11+z*projection_._31;
    const float y=(dx*view_._12+dy*view_._22+dz*view_._32)*projection_._22+z*projection_._32;
    const bool edge = z>0 && (std::abs(x)>.85f*z || y>.72f*z);
    if (!edge && z > 0 && y >= -.85f*z) return false;
    return item.stamps[0]==SceneryStamp(m.vertices,false) &&
           item.stamps[1]==SceneryStamp(m.indices,false) && item.stamps[2]==SceneryStamp(m.art,false);
}

static uint64_t LandPatchKey(const auto &m) {
    // The native land VB contains 9x9 patches. Index ranges change with LOD,
    // but the vertex base identifies the patch across all material layers.
    const auto &draw = m.draw;
    uint64_t key = 14695981039346656037ull;
    auto mix = [&](unsigned value) { key = (key ^ value) * 1099511628211ull; };
    mix(uintptr_t(m.vertices.p)); mix(m.offset); mix(m.stride);
    mix(draw.indexed ? unsigned(draw.baseVertex) + draw.minVertex : draw.first);
    for (const auto &row : m.world.m)
        for (float v : row) mix(std::bit_cast<unsigned>(v));

    return key;
}

void SceneFX::rememberBank(const MirrorMesh &mesh) {
    const auto &m = *mesh;
    const auto key=LandPatchKey(m);
    auto it = riverBanks_.find(key);
    if (it != riverBanks_.end() && it->second.frame != sceneryFrame_) {
        // Replace the complete old material stack, even if a layer was removed.
        retainedLayers_ -= UINT(it->second.layers.size());
        it->second.layers.clear();
        it->second.frame = sceneryFrame_;
    }
    if (retainedLayers_ >= MaxBankDraws || (it == riverBanks_.end() && riverBanks_.size() >= MaxBankDraws))
        return;
    D3DVERTEXBUFFER_DESC vb{};
    D3DINDEXBUFFER_DESC ib{};
    D3DSURFACE_DESC mask{};
    if (FAILED(m.vertices->GetDesc(&vb)) || (m.indices.p && FAILED(m.indices->GetDesc(&ib))) ||
        (m.terrainMask.p && FAILED(static_cast<IDirect3DTexture9 *>(m.terrainMask.p)->GetLevelDesc(0,&mask))) ||
        ((vb.Usage | ib.Usage | mask.Usage) & (D3DUSAGE_DYNAMIC | D3DUSAGE_RENDERTARGET))) return;
    BankLayer layer{mesh, {SceneryStamp(m.vertices,true), SceneryStamp(m.indices,true),
                           SceneryStamp(m.art,true), SceneryStamp(m.terrainMask,true)}, bankCount_};
    if (!layer.stamps[0] || (m.indices.p && !layer.stamps[1]) || !layer.stamps[2] ||
        (m.terrainMask.p && !layer.stamps[3])) return;
    if (it == riverBanks_.end()) it = riverBanks_.try_emplace(key).first;
    it->second.frame = sceneryFrame_;
    it->second.layers.push_back(std::move(layer));
    ++retainedLayers_;
}

void SceneFX::recoverBanks() {
    // A land patch's world matrix is normally identity, so projecting its
    // translation to test the frustum would test the origin of the entire map.
    std::vector<const BankLayer *> missing;
    for (auto it=riverBanks_.begin(); it!=riverBanks_.end();) {
        auto &patch = it->second;
        if (patch.frame == sceneryFrame_) { ++it; continue; }
        UINT triangles = 0;
        bool valid = !patch.layers.empty();
        for (const auto &layer : patch.layers) {
            const auto &m = *layer.mesh;
            if (layer.stamps[0]!=SceneryStamp(m.vertices,false) ||
                layer.stamps[1]!=SceneryStamp(m.indices,false) ||
                layer.stamps[2]!=SceneryStamp(m.art,false) ||
                layer.stamps[3]!=SceneryStamp(m.terrainMask,false)) {
                valid = false;
                break;
            }
            triangles += m.draw.primitives;
        }
        if (!valid) {
            retainedLayers_ -= UINT(patch.layers.size());
            it = riverBanks_.erase(it);
            continue;
        }
        ++it;
        if (patch.layers.size()>MaxBankDraws-bankCount_ || triangles>MaxBankTriangles-bankTriangles_) continue;
        for (const auto &layer : patch.layers) missing.push_back(&layer);
        bankCount_ += UINT(patch.layers.size());
        bankTriangles_ += triangles;
    }
    // Base terrain writes coverage. Masked layers only blend at equal depth.
    std::sort(missing.begin(),missing.end(),[](const BankLayer *a,const BankLayer *b) {
        const bool maskA = a->mesh->terrainMask.p != nullptr, maskB = b->mesh->terrainMask.p != nullptr;
        return maskA != maskB ? !maskA : a->order < b->order;
    });
    for (const auto *layer : missing) {
        layer->mesh->view = view_;
        riverDraws_.push_back(layer->mesh);
    }
}

void SceneFX::recoverScenery(bool river, float distance) {
    auto &cache = river ? riverScenery_ : pavingScenery_;
    auto &count = river ? riverCount_ : mirrorCount_;
    auto &triangles = river ? riverTriangles_ : mirrorTriangles_;
    auto &queue = river ? riverDraws_ : mirrorDraws_;
    for (auto it=cache.begin(); it!=cache.end();) {
        auto &item = it->second;
        if (item.frame == sceneryFrame_) { ++it; continue; }
        auto &m = *item.mesh;
        // Reflective surfaces can stay visible while the camera sweeps past a placement
        // and back. A pivot behind the eye must not evict the reflected mesh.
        if (!reusable(item)) {
            it=cache.erase(it);
            continue;
        }
        ++it;
        if (count >= (river ? 3072u : 1536u) ||
            m.draw.primitives > (river ? 900000u : 500000u) - triangles) continue;
        m.view = view_;
        m.lighting[1][3] = distance;
        queue.push_back(item.mesh);
        ++count;
        triangles += m.draw.primitives;
    }
}

void SceneFX::captureScenery(const Settings &s, SurfaceDraw geometry, DWORD fvf) {
    if (!camera_ || !geometry.primitives) return;
    const bool water = s.waterV2 && !s.iceWater && riverCapture_ && !riverSeen_ && !riverFailed_;
    const bool paving = !fastFrame_ && fvf == 0x112 && surfaceCaptured_ && s.sceneQuality &&
                        s.surfaceReflections && s.surfaceStrength > 0 && !mirrorFailed_;
    if (!water && !paving) return;
    Com<IDirect3DBaseTexture9> texture;
    if (FAILED(device_->GetTexture(0, texture.out())) || !texture.p || texture->GetType()!=D3DRTYPE_TEXTURE) return;
    if (water) captureMirror(geometry, texture, 320.f, true);
    if (paving) captureMirror(geometry, texture, s.surfaceDistance);
}

void SceneFX::captureMirror(SurfaceDraw draw, IDirect3DBaseTexture9 *art, float distance, bool river) {
    const performance::EffectReads::Input inputState(device_);
    // A dense town can submit thousands of terrain layers before the first
    // bridge or tree. Bound terrain independently so it cannot starve rigid meshes.
    DWORD fvf = 0;
    if (river && FAILED(inputState.GetFVF(&fvf))) return;
    const bool bank = river && fvf == 0x212;
    auto &count = bank ? bankCount_ : river ? riverCount_ : mirrorCount_;
    auto &triangles = bank ? bankTriangles_ : river ? riverTriangles_ : mirrorTriangles_;
    auto &queue = river ? riverDraws_ : mirrorDraws_;
    // Limit both CPU submission and GPU work even in crowded towns. UP draws
    // and skinned/instanced geometry cannot safely be replayed as rigid meshes.
    const UINT drawLimit = bank ? MaxBankDraws : river ? 3072u : 1536u;
    const UINT triangleLimit = bank ? MaxBankTriangles : river ? 900000u : 500000u;
    if ((river ? riverFailed_ : mirrorFailed_) || count >= drawLimit || !draw.primitives ||
        draw.primitives > triangleLimit - triangles ||
        (draw.type != D3DPT_TRIANGLELIST && !(river && draw.type == D3DPT_TRIANGLESTRIP))) return;
    DWORD z = 0, write = 0, blend = 0, test = 0;
    inputState.GetRenderState(D3DRS_ZENABLE, &z);
    inputState.GetRenderState(D3DRS_ZWRITEENABLE, &write);
    inputState.GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    inputState.GetRenderState(D3DRS_ALPHATESTENABLE, &test);
    if (!z || !write) return;
    bool maskedTerrain = false;
    if (blend && !test) {
        // Neuz draws solid banks with blending enabled even on the base
        // layer. Replay its first UV set, never a translucent mask as a wall.
        DWORD src = 0, dst = 0, op = 0, arg = 0;
        if (!bank ||
            FAILED(inputState.GetRenderState(D3DRS_SRCBLEND, &src)) || src != D3DBLEND_SRCALPHA ||
            FAILED(inputState.GetRenderState(D3DRS_DESTBLEND, &dst)) || dst != D3DBLEND_INVSRCALPHA ||
            FAILED(inputState.GetTextureStageState(1, D3DTSS_ALPHAOP, &op))) return;
        if (op != D3DTOP_DISABLE) {
            if (op != D3DTOP_SELECTARG1 && op != D3DTOP_SELECTARG2) return;
            if (FAILED(inputState.GetTextureStageState(1, op == D3DTOP_SELECTARG1 ? D3DTSS_ALPHAARG1 :
                                                    D3DTSS_ALPHAARG2, &arg))) return;
            if (arg != D3DTA_CURRENT && arg != D3DTA_TEXTURE) return;
            maskedTerrain = arg == D3DTA_TEXTURE;
        }
    }
    Com<IDirect3DVertexShader9> vs;
    Com<IDirect3DPixelShader9> ps;
    D3DMATRIX view{}, projection{};
    D3DVIEWPORT9 vp{};
    UINT frequency = 0;
    D3DSURFACE_DESC info{};
    if (FAILED(inputState.GetVertexShader(vs.out())) || vs.p ||
        FAILED(inputState.GetPixelShader(ps.out())) || ps.p ||
        FAILED(inputState.GetStreamSourceFreq(0, &frequency)) || frequency != 1 ||
        FAILED(inputState.GetViewport(&vp)) || vp.X != viewport_.X || vp.Y != viewport_.Y ||
        vp.Width != viewport_.Width || vp.Height != viewport_.Height ||
        FAILED(inputState.GetTransform(D3DTS_VIEW, &view)) ||
        FAILED(inputState.GetTransform(D3DTS_PROJECTION, &projection)) ||
        FAILED(static_cast<IDirect3DTexture9 *>(art)->GetLevelDesc(0, &info)) ||
        (info.Usage & D3DUSAGE_RENDERTARGET)) return;
    if (!terrain_capture::compatible(view,projection,view_,projection_)) return;
    auto cmd = command<MirrorDraw>(performance::EffectReads::enabled(device_));
    if (maskedTerrain) {
        DWORD coord = 0, transform = 0;
        if (FAILED(device_->GetTextureStageState(1, D3DTSS_TEXCOORDINDEX, &coord)) || coord != 1 ||
            FAILED(device_->GetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS, &transform)) || transform ||
            FAILED(device_->GetTexture(1, cmd->terrainMask.out())) || !cmd->terrainMask.p ||
            cmd->terrainMask->GetType() != D3DRTYPE_TEXTURE) return;
        cmd->lighting[2][3] = 1.f;
    }
    if (FAILED(inputState.GetTransform(D3DTS_WORLD, &cmd->world)) ||
        FAILED(device_->GetStreamSource(0, cmd->vertices.out(), &cmd->offset, &cmd->stride)) ||
        !cmd->vertices.p || cmd->stride < (maskedTerrain ? 40u : 32u) ||
        (draw.indexed && (FAILED(device_->GetIndices(cmd->indices.out())) || !cmd->indices.p))) return;
    cmd->view = river ? view : view_;
    if (!river) terrain_capture::alignWorld(cmd->world,view,view_);
    cmd->draw = draw;
    cmd->art.p = art;
    art->AddRef();
    inputState.GetRenderState(D3DRS_CULLMODE, &cmd->cull);
    DWORD lit = 0, ambient = 0, ref = 0;
    inputState.GetRenderState(D3DRS_LIGHTING, &lit);
    inputState.GetRenderState(D3DRS_AMBIENT, &ambient);
    if (test) inputState.GetRenderState(D3DRS_ALPHAREF, &ref);
    auto &light = cmd->lighting;
    light[0][3] = test ? std::max(1u, unsigned(ref & 255)) / 255.f : 0.f;
    light[1][3] = distance;
    D3DMATERIAL9 mat{};
    D3DLIGHT9 sun{};
    BOOL enabled = FALSE;
    if (lit && SUCCEEDED(device_->GetMaterial(&mat))) {
        light[0][0] = mat.Emissive.r + mat.Ambient.r * ((ambient >> 16) & 255) / 255.f;
        light[0][1] = mat.Emissive.g + mat.Ambient.g * ((ambient >> 8) & 255) / 255.f;
        light[0][2] = mat.Emissive.b + mat.Ambient.b * (ambient & 255) / 255.f;
        if (SUCCEEDED(inputState.GetLightEnable(0, &enabled)) && enabled &&
            SUCCEEDED(inputState.GetLight(0, &sun)) && sun.Type == D3DLIGHT_DIRECTIONAL) {
            light[1][0] = mat.Diffuse.r * sun.Diffuse.r;
            light[1][1] = mat.Diffuse.g * sun.Diffuse.g;
            light[1][2] = mat.Diffuse.b * sun.Diffuse.b;
            light[2][0] = -sun.Direction.x;
            light[2][1] = -sun.Direction.y;
            light[2][2] = -sun.Direction.z;
        }
    } else light[0][0] = light[0][1] = light[0][2] = 1;
    if (!memcmp(&cmd->view, &view_, sizeof(view)) && !(info.Usage & D3DUSAGE_DYNAMIC)) {
        if (bank) rememberBank(cmd);
        else rememberScenery(river ? riverScenery_ : pavingScenery_, cmd, river ? 3072u : 1536u);
    }
    queue.push_back(std::move(cmd));
    ++count;
    triangles += draw.primitives;
    // Keep the bounded rigid queue until the paving mask includes the plaza.
    // Resource write barriers still flush both queues before any mutation.
    if (river && queue.size() == 256) flushSurfaces(true);
}

// Called inside the same StateGuard and resource barriers as the material replay.
// Keep the plane and depth across batches, never across frames.
bool SceneFX::replayMirror(bool river) {
    if (!river && surfaceMaskNeedsClear_) return false;
    auto &ready = river ? riverReady_ : mirrorReady_;
    auto &level = river ? riverLevel_ : mirrorPlane_;
    auto &color = river ? riverColor_ : mirrorColor_;
    auto &depth = river ? riverDepth_ : mirrorDepth_;
    auto &vs = river ? riverVS_ : mirrorVS_;
    auto &ps = river ? riverPS_ : mirrorPS_;
    D3DSURFACE_DESC info{};
    if (river && (!riverSamples_.texture.p || !worldDepth_.p || FAILED(worldDepth_->GetDesc(&info)))) return false;
    const UINT w = river ? info.Width : surfaceMask_.width, h = river ? info.Height : surfaceMask_.height;
    auto &planeShader = river ? riverPlanePS_ : mirrorPlanePS_;
    if (!ready) {
        if (color.width != w || color.height != h) depth.out();
        if ((!planeShader.p && FAILED(device_->CreatePixelShader(
                river ? ShaderRiverPlanePS : ShaderMirrorPlanePS, planeShader.out()))) ||
            (!vs.p && FAILED(device_->CreateVertexShader(river ? ShaderRiverMirrorVS : ShaderMirrorVS, vs.out()))) ||
            (!ps.p && FAILED(device_->CreatePixelShader(river ? ShaderRiverMirrorPS : ShaderMirrorPS, ps.out()))) ||
            !level.make(device_, 1, 1, D3DFMT_A32B32G32R32F) || !color.make(device_, w, h) ||
            (!depth.p && FAILED(device_->CreateDepthStencilSurface(
                w, h, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, depth.out(), nullptr)))) return false;
    }
    for (auto key : {D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE, D3DRS_FOGENABLE, D3DRS_STENCILENABLE,
                     D3DRS_SCISSORTESTENABLE, D3DRS_SRGBWRITEENABLE, D3DRS_CLIPPLANEENABLE, D3DRS_WRAP0,
                     D3DRS_DEPTHBIAS, D3DRS_SLOPESCALEDEPTHBIAS}) device_->SetRenderState(key, 0);
    device_->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
    device_->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    device_->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xffffffff);
    device_->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    if (!ready) {
        if (!river) pairedMirror_ = streetSeen_ && raisedPavingSeen_;
        const float region[] = {float(viewport_.X)/w, float(viewport_.Y)/h,
                                float(viewport_.Width)/w, float(viewport_.Height)/h};
        device_->SetPixelShaderConstantF(1, region, 1);
        device_->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device_->SetRenderState(D3DRS_ZENABLE, FALSE);
        device_->SetVertexShader(nullptr);
        device_->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        PointSampler point(device_, 0);
        if (river) {
            // Reduce in parallel before voting on the single mirror plane.
            // A missed grid discards its write, retaining just the elevation.
            const float history[] = {riverLevelInitialized_ ? 1.f : 0.f, 0, 0, 0};
            if ((!riverBlockPS_.p && FAILED(device_->CreatePixelShader(ShaderRiverBlockPS, riverBlockPS_.out()))) ||
                !riverBlocks_.make(device_, 16, 12, D3DFMT_A32B32G32R32F) ||
                FAILED(device_->SetPixelShaderConstantF(0, history, 1)) ||
                !pass(riverBlocks_, riverBlockPS_, riverSamples_.texture) ||
                !pass(level, planeShader, riverBlocks_.texture)) return false;
            riverLevelInitialized_ = true;
        } else if (!pass(level, planeShader, surfaceMask_.texture)) return false;
    }
    device_->SetDepthStencilSurface(nullptr);
    if (FAILED(device_->SetRenderTarget(0, color.surface)) ||
        FAILED(device_->SetDepthStencilSurface(depth)) ||
        FAILED(device_->SetViewport(&viewport_)) ||
        FAILED(device_->SetVertexShader(vs)) || FAILED(device_->SetPixelShader(ps)) ||
        FAILED(device_->SetFVF(0x112))) return false;
    if (!ready && FAILED(device_->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1, 0)))
        return false;
    constexpr DWORD plane = D3DVERTEXTEXTURESAMPLER0;
    device_->SetSamplerState(plane, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    device_->SetSamplerState(plane, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    device_->SetSamplerState(plane, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    if (FAILED(device_->SetTexture(plane, level.texture))) return false;
    for (auto key : {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER})
        device_->SetSamplerState(0, key, D3DTEXF_LINEAR);
    for (auto key : {D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV})
        device_->SetSamplerState(0, key, D3DTADDRESS_WRAP);
    device_->SetRenderState(D3DRS_ZENABLE, TRUE);
    device_->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    device_->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    device_->SetVertexShaderConstantF(8, &projection_.m[0][0], 4);
    // Both levels share one color/depth pair. Their receiver pixels are disjoint.
    const bool paired = !river && pairedMirror_;
    if (paired) {
        const float sampling[] = {1.f/w, 1.f/h, 0, 0};
        if (FAILED(device_->SetTexture(2, surfaceMask_.texture)) ||
            FAILED(device_->SetPixelShaderConstantF(3, sampling, 1))) return false;
        for (auto key : {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER})
            device_->SetSamplerState(2, key, D3DTEXF_POINT);
        device_->SetSamplerState(2, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        device_->SetSamplerState(2, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    if (!river && !paired) {
        const float single[4] = {};
        if (FAILED(device_->SetVertexShaderConstantF(12, single, 1))) return false;
    }
    bool overlay = false;
    performance::effectStats.mirror+=DWORD(river?riverDraws_.size():mirrorDraws_.size());
    performance::EffectReplay bindings(device_);
    for (const auto &cmd : (river ? riverDraws_ : mirrorDraws_)) {
        if (overlay != (cmd->terrainMask.p != nullptr)) {
            overlay = !overlay;
            // Blend the secondary terrain UV only over matching bank depth.
            // Preserve target alpha, which distinguishes scenery from sky.
            if (overlay) {
                if (!riverLayerVS_.p && FAILED(device_->CreateVertexShader(ShaderRiverLayerVS, riverLayerVS_.out())))
                    return false;
                bindings.SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
                bindings.SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
                bindings.SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
                for (auto key : {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER})
                    bindings.SetSamplerState(1, key, D3DTEXF_LINEAR);
                for (auto key : {D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV})
                    bindings.SetSamplerState(1, key, D3DTADDRESS_CLAMP);
                bindings.SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            }
            if (FAILED(device_->SetVertexShader(overlay ? riverLayerVS_.p : vs.p)) ||
                FAILED(bindings.SetFVF(overlay ? 0x212 : 0x112))) return false;
            bindings.SetRenderState(D3DRS_ALPHABLENDENABLE, overlay);
            bindings.SetRenderState(D3DRS_COLORWRITEENABLE, overlay ? 7 : 15);
            bindings.SetRenderState(D3DRS_ZFUNC, overlay ? D3DCMP_EQUAL : D3DCMP_LESSEQUAL);
        }
        if (overlay && FAILED(bindings.SetTexture(1, cmd->terrainMask))) return false;
        bindings.SetRenderState(D3DRS_CULLMODE, cmd->cull == D3DCULL_CW ? D3DCULL_CCW :
                                cmd->cull == D3DCULL_CCW ? D3DCULL_CW : D3DCULL_NONE);
        if (FAILED(bindings.SetVertexShaderConstantF(0, &cmd->world.m[0][0], 4)) ||
            FAILED(bindings.mirrorView(&cmd->view.m[0][0]))) return false;
        bindings.SetPixelShaderConstantF(0, cmd->lighting[0], 3);
        if (FAILED(bindings.SetTexture(0, cmd->art)) ||
            FAILED(bindings.SetStreamSource(0, cmd->vertices, cmd->offset, cmd->stride))) return false;
        const auto &draw = cmd->draw;
        if (draw.indexed && FAILED(bindings.SetIndices(cmd->indices))) return false;
        for (int layer = 0; layer <= int(paired); ++layer) {
            if (paired) {
                const float select[] = {float(layer), 1, 0, 0};
                if (FAILED(device_->SetVertexShaderConstantF(12, select, 1))) return false;
            }
            if (draw.indexed) {
                if (FAILED(device_->DrawIndexedPrimitive(draw.type, draw.baseVertex, draw.minVertex,
                                                         draw.vertices, draw.first, draw.primitives))) return false;
            } else if (FAILED(device_->DrawPrimitive(draw.type, draw.first, draw.primitives))) return false;
        }
    }
    device_->SetTexture(plane, nullptr);
    ready = true;
    return true;
}

bool SceneFX::outsideSurface(const Settings &s, SurfaceDraw geometry, const D3DMATRIX &model, const D3DMATRIX &view) const {
    Com<IDirect3DVertexBuffer9> buffer;
    UINT offset=0,stride=0;
    const int64_t first=geometry.indexed ? int64_t(geometry.baseVertex)+geometry.minVertex : geometry.first;
    D3DMATRIX projection{};
    if (FAILED(device_->GetTransform(D3DTS_PROJECTION,&projection)) ||
        !terrain_capture::compatible(view,projection,view_,projection_)) return false;
    auto world=model;
    terrain_capture::alignWorld(world,view,view_);
    const float region[]={eye_[0],eye_[2],std::max(36.f,s.surfaceDistance)};
    return SUCCEEDED(device_->GetStreamSource(0,buffer.out(),&offset,&stride)) && buffer.p &&
           grass_bounds::outside(buffer,offset,stride,first,geometry.vertices,world,region);
}

void SceneFX::captureSurface(const Settings &s, DrawCall draw, SurfaceDraw geometry) {
    const performance::EffectReads::Input inputState(device_);
    if ((!s.surfaceReflections || s.surfaceStrength <= 0) && !s.puddles) return;
    if (!camera_) return;
    DWORD fvf=0,z=0,write=0,test=0,blend=0,src=0,dst=0;
    inputState.GetFVF(&fvf);
    if (fvf != 0x112 && fvf != 0x212) return; // Rigid mesh / native two-UV terrain only.
    Com<IDirect3DBaseTexture9> texture;
    if(FAILED(device_->GetTexture(0,texture.out())) || !texture.p || texture->GetType()!=D3DRTYPE_TEXTURE) return;
    emissive(static_cast<IDirect3DTexture9 *>(texture.p));
    DWORD tag=0,size=4;
    texture->GetPrivateData(EmitterTag,&tag,&size);
    unsigned kind=tag&512?3:tag&64?2:tag&32?1:0;
    const unsigned ground=tag&2048?1:tag&4096?2:0;
    if (!kind && s.puddles && ground && fvf==0x212) kind=3+ground;
    if(!kind && (fvf!=0x212 || !surfaceCaptured_)) return;
    inputState.GetRenderState(D3DRS_ZENABLE,&z);
    inputState.GetRenderState(D3DRS_ZWRITEENABLE,&write);
    inputState.GetRenderState(D3DRS_ALPHATESTENABLE,&test);
    inputState.GetRenderState(D3DRS_ALPHABLENDENABLE,&blend);
    inputState.GetRenderState(D3DRS_SRCBLEND,&src);
    inputState.GetRenderState(D3DRS_DESTBLEND,&dst);
    // Native foliage can leave alpha testing enabled on opaque terrain layers.
    // Include recognized reflective paving even with puddles disabled.
    const bool bridgeDeck = (tag & 8192) != 0;
    const bool opaqueTerrain = (fvf == 0x212 && kind) || (fvf == 0x112 && bridgeDeck);
    if (!z || (!write && !blend) || (test && !opaqueTerrain) || (blend && (fvf!=0x212 || src!=D3DBLEND_SRCALPHA ||
                                                          dst!=D3DBLEND_INVSRCALPHA))) return;
    Com<IDirect3DVertexShader9> vs;
    Com<IDirect3DPixelShader9> ps;
    inputState.GetVertexShader(vs.out()); inputState.GetPixelShader(ps.out());
    if(vs.p || ps.p) return;
    D3DMATRIX matrices[3]{};
    inputState.GetTransform(D3DTS_WORLD,matrices);
    inputState.GetTransform(D3DTS_VIEW,matrices+1);
    inputState.GetTransform(D3DTS_PROJECTION,matrices+2);
    if(!terrain_capture::compatible(matrices[1],matrices[2],view_,projection_)) return;
    // Restrict the receiver mask to nearby streets. Cull by the entire
    // vertex range, including eraser layers, never just a patch origin.
    if (fastFrame_ && geometry.primitives && outsideSurface(s,geometry,matrices[0],matrices[1])) return;
    // A masked layer may use the depth already written by the terrain base.
    // Unknown layers erase reflectivity only through their native coverage.
    bool blendMap=false;
    if(blend && !terrain_capture::coverage(device_,blendMap)) return;
    if(!write && !blendMap) return;
    if(blendMap) {
        DWORD coordinate=0,transform=0;
        device_->GetTextureStageState(1,D3DTSS_TEXCOORDINDEX,&coordinate);
        device_->GetTextureStageState(1,D3DTSS_TEXTURETRANSFORMFLAGS,&transform);
        if(coordinate!=1 || transform) return;
    }
    if((!surfaceVS_.p && FAILED(device_->CreateVertexShader(ShaderSurfaceVS,surfaceVS_.out()))) ||
       (!surfaceMaskPS_.p && FAILED(device_->CreatePixelShader(ShaderSurfaceMaskPS,surfaceMaskPS_.out())))) return;
    D3DSURFACE_DESC desc{};
    D3DVIEWPORT9 vp{};
    if(FAILED(inputState.GetOutput(&desc)) ||
       FAILED(inputState.GetViewport(&vp)) || vp.X!=viewport_.X || vp.Y!=viewport_.Y ||
       vp.Width!=viewport_.Width || vp.Height!=viewport_.Height) return;
    if (surfaceMask_.width != desc.Width || surfaceMask_.height != desc.Height) {
        surfaceMaskDepth_.out();
        surfaceMaskNeedsClear_ = true;
    }
    if (!surfaceMask_.make(device_,desc.Width,desc.Height,D3DFMT_A32B32G32R32F)) return;
    auto command=this->command<SurfaceCommand>(performance::EffectReads::enabled(device_));
    command->draw=geometry; command->fvf=fvf; command->blend=blend!=0;
    memcpy(command->matrices,matrices,sizeof(matrices));
    float material[]={kind>=4?0.f:kind>=2?.8f:kind==1?.55f:0.f,kind>=2?.4f:.8f,blendMap?1.f:0.f,bridgeDeck?-1.f:kind==3?1.f:0.f};
    if ((tag & 16384) && (tag>>16) < std::size(SurfaceIdentities)) {
        const auto &road = SurfaceIdentities[tag>>16];
        const bool summer = s.flarisSummer && flaris_;
        material[0] = float(summer ? road.summerReflectance : road.reflectance)/100.f;
        material[1] = float(summer ? road.summerRoughness : road.roughness)/100.f;
    } else if (kind && kind<=3 && (tag>>16)) {
        material[0]=float((tag>>16)&255)/100.f;
        material[1]=float(tag>>24)/100.f;
    }
    material[0]*=s.surfaceReflections?s.surfaceStrength:0.f;
    if (material[0] > 0) {
        if (fvf == 0x212) streetSeen_ = true;
        else raisedPavingSeen_ = true;
    }
    const float puddleParameters[]={s.puddles?puddles_.water:0.f,s.puddleSize,s.puddleCoverage,s.puddleStrength,
        kind==4?s.puddleGrass:kind==5?s.puddleSoil:kind?s.puddleCity:0.f,kind==4?1.f:kind==5?2.f:0.f,s.puddleGrass,s.surfaceRoughness,
        float(GetTickCount64()%60000)*.001f,puddleRain_,s.puddleRipples,0};
    memcpy(command->puddles,puddleParameters,sizeof(puddleParameters));
    memcpy(command->eye,eye_,sizeof(eye_));
    memcpy(command->material,material,sizeof(material));
    command->depth[0]=matrices[2]._43;
    DWORD depthBias=0,slopeBias=0;
    inputState.GetRenderState(D3DRS_DEPTHBIAS,&depthBias);
    inputState.GetRenderState(D3DRS_SLOPESCALEDEPTHBIAS,&slopeBias);
    memcpy(command->depth+1,&depthBias,4);memcpy(command->depth+2,&slopeBias,4);
    command->art.p=texture.p;texture->AddRef();
    if(blendMap && (FAILED(device_->GetTexture(1,command->blendMap.out())) || !command->blendMap.p ||
                    command->blendMap->GetType()!=D3DRTYPE_TEXTURE)) return;
    inputState.GetRenderState(D3DRS_CULLMODE,&command->cull);
    const D3DSAMPLERSTATETYPE samplerKeys[]={D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER,D3DSAMP_ADDRESSU,D3DSAMP_ADDRESSV,D3DSAMP_MIPFILTER,D3DSAMP_MAXANISOTROPY};
    for(DWORD sampler=0;sampler<2;++sampler)for(int i=0;i<6;++i)
        inputState.GetSamplerState(sampler,samplerKeys[i],&command->samplers[sampler][i]);
    D3DSURFACE_DESC coverage{};
    const bool stableCoverage=!command->blendMap.p || (command->blendMap->GetType()==D3DRTYPE_TEXTURE &&
        SUCCEEDED(static_cast<IDirect3DTexture9*>(command->blendMap.p)->GetLevelDesc(0,&coverage)) &&
        !(coverage.Usage&D3DUSAGE_RENDERTARGET));
    if(stableCoverage && geometry.primitives && SUCCEEDED(device_->GetStreamSource(0,command->vertices.out(),&command->offset,&command->stride)) &&
       command->vertices.p && (!geometry.indexed ||
           (SUCCEEDED(device_->GetIndices(command->indices.out())) && command->indices.p))) {
        // Retain GPU resources, never the borrowed DrawCall closure. Native resource
        // writes flush this batch before changing the referenced geometry or coverage.
        if(surfaceCommands_.size()>=256)flushSurfaces(true);
        surfaceCommands_.push_back(std::move(command));
        surfaceCaptured_=true;
        return;
    }
    // UP pointers cease to be valid when the intercepted call returns.
    flushSurfaces(true);
    StateGuard state(device_);if(!state.valid())return;state.isolateTargets();
    if(!beginSurfaceMask())return;
    performance::EffectReplay bindings(device_,false);
    applySurface(*command,bindings);
    if(SUCCEEDED(draw())) {
        if(command->blend) {
            device_->SetRenderState(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_BLUE);
            device_->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
            if(FAILED(draw()))return;
        }
        surfaceCaptured_=true;
    }
}
bool SceneFX::beginSurfaceMask() {
    if(!surfaceMask_.surface.p || FAILED(device_->SetRenderTarget(0,surfaceMask_.surface)))return false;
    // A lower patch submitted later can project onto the visible street. Keep
    // the nearest receiver across batches, allowing layers at equal depth.
    // Never bind or clear the client's depth buffer during material replay.
    if (!surfaceMaskDepth_.p && FAILED(device_->CreateDepthStencilSurface(
            surfaceMask_.width, surfaceMask_.height, D3DFMT_D24S8, D3DMULTISAMPLE_NONE,
            0, FALSE, surfaceMaskDepth_.out(), nullptr))) return false;
    if (FAILED(device_->SetDepthStencilSurface(surfaceMaskDepth_))) return false;
    device_->SetRenderState(D3DRS_SCISSORTESTENABLE,FALSE);
    if(surfaceMaskNeedsClear_) {
        if(FAILED(device_->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0,1,0)))return false;
        surfaceMaskNeedsClear_=false;
    }
    device_->SetViewport(&viewport_);
    device_->SetVertexShader(surfaceVS_); device_->SetPixelShader(surfaceMaskPS_);
    device_->SetRenderState(D3DRS_ZENABLE,TRUE);
    device_->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
    device_->SetRenderState(D3DRS_ZFUNC,D3DCMP_LESSEQUAL);
    // Compare geometry. The mask shader separately accounts for native depth bias.
    for(auto key:{D3DRS_DEPTHBIAS,D3DRS_SLOPESCALEDEPTHBIAS,D3DRS_ALPHATESTENABLE,D3DRS_FOGENABLE,
                  D3DRS_STENCILENABLE,D3DRS_SRGBWRITEENABLE,
                  D3DRS_CLIPPLANEENABLE}) device_->SetRenderState(key,FALSE);
    // Coverage and roughness accumulate together. Receiver height is written separately
    // without blending so varying terrain alpha cannot accumulate FP16 height error.
    device_->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE,TRUE);
    device_->SetRenderState(D3DRS_SRCBLENDALPHA,D3DBLEND_ONE);
    device_->SetRenderState(D3DRS_DESTBLENDALPHA,D3DBLEND_INVSRCALPHA);
    device_->SetRenderState(D3DRS_BLENDOPALPHA,D3DBLENDOP_ADD);
    for(int i=0;i<4;++i)device_->SetRenderState(D3DRENDERSTATETYPE(D3DRS_WRAP0+i),0);
    device_->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
    device_->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
    device_->SetRenderState(D3DRS_BLENDOP,D3DBLENDOP_ADD);
    device_->SetRenderState(D3DRS_MULTISAMPLEMASK,0xffffffff);
    device_->SetRenderState(D3DRS_FILLMODE,D3DFILL_SOLID);
    return true;
}
void SceneFX::applySurface(const SurfaceCommand &command,performance::EffectReplay &bindings) {
    bindings.SetRenderState(D3DRS_COLORWRITEENABLE,command.blend?
        D3DCOLORWRITEENABLE_RED|D3DCOLORWRITEENABLE_GREEN|D3DCOLORWRITEENABLE_ALPHA:15);
    bindings.SetFVF(command.fvf);
    bindings.SetTexture(0,command.art);bindings.SetTexture(1,command.blendMap);
    bindings.SetVertexShaderConstantF(0,&command.matrices[0].m[0][0],12);
    bindings.surfaceConstant<0,0,1>(command.material);
    bindings.surfaceConstant<59,1,1>(command.depth);
    bindings.surfaceConstant<61,2,3>(command.puddles);
    bindings.surfaceConstant<11,3,1>(command.eye);
    bindings.SetRenderState(D3DRS_ALPHABLENDENABLE,command.blend);
    bindings.SetRenderState(D3DRS_CULLMODE,command.cull);
    const D3DSAMPLERSTATETYPE keys[]={D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER,D3DSAMP_ADDRESSU,D3DSAMP_ADDRESSV,D3DSAMP_MIPFILTER,D3DSAMP_MAXANISOTROPY};
    for(DWORD sampler=0;sampler<2;++sampler)for(int i=0;i<6;++i)
        bindings.SetSamplerState(sampler,keys[i],command.samplers[sampler][i]);
    if(command.blendMap.p) {
        bindings.SetSamplerState(1,D3DSAMP_MAXMIPLEVEL,0);
        bindings.SetSamplerState(1,D3DSAMP_MIPMAPLODBIAS,0);
        bindings.SetSamplerState(1,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
        bindings.SetSamplerState(1,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
        bindings.SetSamplerState(1,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
    }
}
#include "shadow_fx.inc"

void SceneFX::flushSurfaces(bool deferMirror,bool finalPass) {
    // Internal batch limits and UP draws do not mutate buffered meshes. Wait
    // for the remaining receiver layers unless a real write barrier intervenes.
    finishShadowGroup();
    // Internal limits for a different queue need not break a static pass.
    // Resource writes always enter with deferMirror=false.
    const bool world = !shadows_[0].commands.empty() && (!deferMirror || !staticShadows_.enabled);
    const bool cast = world || !shadows_[1].commands.empty();
    if(!cast && surfaceCommands_.empty() && riverDraws_.empty() && (deferMirror || mirrorDraws_.empty()))return;
    StateGuard state(device_);
    if(state.valid()) {
        state.isolateTargets();
        performance::effectStats.surface+=DWORD(surfaceCommands_.size());
        performance::EffectReplay bindings(device_,!surfaceCommands_.empty());
        if(!surfaceCommands_.empty() && beginSurfaceMask())for(const auto &command:surfaceCommands_) {
            applySurface(*command,bindings);
            bindings.SetStreamSource(0,command->vertices,command->offset,command->stride);
            const auto &draw=command->draw;
            if(draw.indexed)bindings.SetIndices(command->indices);
            const auto replay=[&] {
                if(draw.indexed)
                    device_->DrawIndexedPrimitive(draw.type,draw.baseVertex,draw.minVertex,draw.vertices,draw.first,draw.primitives);
                else device_->DrawPrimitive(draw.type,draw.first,draw.primitives);
            };
            replay();
            if(command->blend) {
                bindings.SetRenderState(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_BLUE);
                bindings.SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
                replay();
            }
        }
        if (!deferMirror && !mirrorDraws_.empty() && !replayMirror()) mirrorFailed_ = true;
        if (!riverDraws_.empty() && !replayMirror(true)) riverFailed_ = true;
        if (cast && !shadowFailed_ && ((world && !replayShadows(shadows_[0],false,finalPass)) || !replayShadows(shadows_[1],true)))
            shadowFailed_ = true;
    } else {
        if (!deferMirror && !mirrorDraws_.empty()) mirrorFailed_ = true;
        if (!riverDraws_.empty()) riverFailed_ = true;
    }
    if (cast) {
        if (!state.valid()) shadowFailed_ = true;
        if (world) {shadows_[0].commands.clear();classifiedWorld_=0;}
        shadows_[1].commands.clear();
    }
    if (riverFailed_) riverReady_ = false;
    riverDraws_.clear();
    if (mirrorFailed_) mirrorReady_ = false;
    if (!deferMirror) mirrorDraws_.clear();
    surfaceCommands_.clear();
}
void SceneFX::rememberBulb(const D3DMATRIX &m, float x, float y, float z, float radius) {
    Bulb bulb{};
    for (int j=0; j<3; ++j)
        bulb.position[j]=x*m.m[0][j]+y*m.m[1][j]+z*m.m[2][j]+m.m[3][j];
    bulb.radius=std::clamp(radius*std::hypot(m._21,m._22,m._23),3.f,20.f);
    float farthest=0;
    unsigned replace=0;
    for (unsigned i=0;i<cachedBulbs_;++i) {
        if (distanceSquared(bulbs_[i].position,bulb.position)<.04f) { bulbs_[i]=bulb; return; }
        const float d=distanceSquared(bulbs_[i].position,eye_);
        if(d>farthest){replace=i;farthest=d;}
    }
    if (!cachedBulbs_ && !sourceOriginValid_) std::copy_n(eye_,3,sourceOrigin_);
    if(cachedBulbs_<std::size(bulbs_))bulbs_[cachedBulbs_++]=bulb;
    else if(distanceSquared(bulb.position,eye_)<.9f*farthest)bulbs_[replace]=bulb;
}

void SceneFX::selectBulbs(float range) {
    bulbCount_=0;
    if (!camera_ || !cachedBulbs_) return;
    // Cull the sphere, never just the lamp's pivot. A bulb above or behind the
    // camera can still light visible ground. Keep the shader budget at 24.
    struct Candidate { float view[4], distance; };
    Candidate visible[MaxCachedBulbs];
    unsigned count=0;
    const auto &p=projection_;
    const float padX=std::hypot(p._11,1+std::abs(p._31)),padY=std::hypot(p._22,1+std::abs(p._32));
    for(unsigned i=0;i<cachedBulbs_;++i) {
        const auto &b=bulbs_[i];
        const float x=b.position[0]-eye_[0],y=b.position[1]-eye_[1],z=b.position[2]-eye_[2];
        auto &q=visible[count];
        for(int j=0;j<3;++j)q.view[j]=x*view_.m[0][j]+y*view_.m[1][j]+z*view_.m[2][j];
        const float depth=q.view[2],r=b.radius*range;
        if(depth < -r || std::abs(q.view[0]*p._11+depth*p._31)>depth+r*padX ||
                         std::abs(q.view[1]*p._22+depth*p._32)>depth+r*padY)continue;
        q.view[3]=b.radius;
        q.distance=x*x+y*y+z*z;
        ++count;
    }
    bulbCount_=std::min<unsigned>(count,std::size(postBulbs_));
    if(count>bulbCount_)
        std::partial_sort(visible,visible+bulbCount_,visible+count,
                          [](const Candidate &a,const Candidate &b){return a.distance<b.distance;});
    for(unsigned i=0;i<bulbCount_;++i)std::copy_n(visible[i].view,4,postBulbs_[i]);
}

void SceneFX::captureEmitter(const Settings &s, DrawCall draw, UINT primitives) {
    const performance::EffectReads::Input inputState(device_);
    if (!localLights(s) || !camera_)
        return;
    DWORD blend = 0, write = 1, source = 0, dest = 0, fvf = 0;
    inputState.GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    // Cheap geometry filter before hashing. Always require the matching material as well.
    const bool darkon=primitives==582 || primitives==490 || primitives==442 || primitives==76 ||
                      primitives==658 || primitives==566 || primitives==518;
    const bool single=primitives==102 || primitives==106, twin=primitives==182 || primitives==190;
    const bool wall=primitives==69 || primitives==75;
    const bool candidate=darkon || single || twin || wall;
    if ((!blend || emitterDraws_>=96) && !candidate) return;
    inputState.GetFVF(&fvf);
    if ((fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZ || !(fvf & D3DFVF_TEXCOUNT_MASK))
        return;
    if (blend) {
        inputState.GetRenderState(D3DRS_DESTBLEND, &dest);
        inputState.GetRenderState(D3DRS_SRCBLEND, &source);
    }
    const bool additive = dest == D3DBLEND_ONE && (source == D3DBLEND_ONE || source == D3DBLEND_SRCALPHA);
    if (!candidate && !additive && !(dest == D3DBLEND_INVSRCALPHA && source == D3DBLEND_SRCALPHA))
        return;
    Com<IDirect3DPixelShader9> ps;
    inputState.GetPixelShader(ps.out());
    if (ps.p)
        return;
    Com<IDirect3DBaseTexture9> base;
    if (FAILED(device_->GetTexture(0, base.out())) || !base.p || base->GetType() != D3DRTYPE_TEXTURE ||
        !emissive(static_cast<IDirect3DTexture9 *>(base.p)))
        return;
    DWORD emitterTag = 0, tagSize = sizeof(emitterTag);
    base->GetPrivateData(EmitterTag, &emitterTag, &tagSize);
    const bool mask = (emitterTag & 32768) != 0;
    inputState.GetRenderState(D3DRS_ZWRITEENABLE, &write);
    const DWORD fixture=emitterTag >> 16;
    if (fixture) {
        if (!((fixture==1 && darkon) || (fixture==2 && (single || twin)) || (fixture==3 && wall))) return;
        DWORD depth=0;
        if(fvf!=0x112 || !write || FAILED(inputState.GetRenderState(D3DRS_ZENABLE,&depth)) || !depth)return;
    } else if (emitterDraws_>=96 || !blend || (!additive && !(mask && dest==D3DBLEND_INVSRCALPHA && source==D3DBLEND_SRCALPHA)) ||
               (write && !mask)) return;
    // Native glows may be submitted after nameplates. They feed the next frame's cached lights;
    // 3D portraits and overlays with a different camera must never supply scene emitters.
    D3DMATRIX nativeView{}, nativeProjection{};
    if (FAILED(inputState.GetTransform(D3DTS_VIEW, &nativeView)) ||
        FAILED(inputState.GetTransform(D3DTS_PROJECTION, &nativeProjection)))
        return;
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) {
            if (std::abs(nativeProjection.m[row][col] - projection_.m[row][col]) > .00001f)
                return;
            if (row < 3 && col < 3 && std::abs(nativeView.m[row][col] - view_.m[row][col]) > .00001f)
                return;
        }
    D3DMATRIX world{};
    if (FAILED(inputState.GetTransform(D3DTS_WORLD, &world)))
        return;
    // Recover the world anchor before comparing billboard layers or prioritizing sources.
    for (int axis = 0; axis < 3; ++axis)
        world.m[3][axis] += (nativeView._41 - view_._41) * view_.m[axis][0] +
                            (nativeView._42 - view_._42) * view_.m[axis][1] +
                            (nativeView._43 - view_._43) * view_.m[axis][2];
    if (fixture) {
        // Centers in the local space of the opaque body, independent of halo visibility.
        if (darkon) {
            rememberBulb(world,2.84f,5.08f,0,7);
            rememberBulb(world,-1.01f,4.21f,-1.7f,7);
            rememberBulb(world,0,3.71f,.32f,7);
        } else if (wall) {
            rememberBulb(world,-.10f,.02f,0,4.5f);
        } else {
            rememberBulb(world,-.415f,2.52f,0,6);
            if(twin)rememberBulb(world,1.395f,2.18f,0,6);
        }
        return;
    }
    DWORD lighting = 0, test = 0, transform = 0, coordinate = 0;
    inputState.GetRenderState(D3DRS_LIGHTING, &lighting);
    inputState.GetRenderState(D3DRS_ALPHATESTENABLE, &test);
    inputState.GetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, &transform);
    inputState.GetTextureStageState(0, D3DTSS_TEXCOORDINDEX, &coordinate);
    if ((!mask && (lighting || test)) || transform || coordinate)
        return;
    // Captured Flaris windows/signs sometimes retain SELECTARG1(CURRENT) in stage 1.
    // Accept only exact pass-through stages, not multitexture materials whose emission
    // this single-texture capture cannot reproduce. Additive ONE ignores native alpha.
    for (DWORD stage = 1; stage < 8; ++stage) {
        DWORD op = 0, argument = 0, alphaOp = 0, alphaArgument = 0;
        if (FAILED(inputState.GetTextureStageState(stage, D3DTSS_COLOROP, &op))) return;
        if (op == D3DTOP_DISABLE) break;
        if ((op != D3DTOP_SELECTARG1 && op != D3DTOP_SELECTARG2) ||
            FAILED(inputState.GetTextureStageState(stage,
                op == D3DTOP_SELECTARG1 ? D3DTSS_COLORARG1 : D3DTSS_COLORARG2, &argument)) ||
            argument != D3DTA_CURRENT) return;
        if (source == D3DBLEND_ONE) continue;
        if (FAILED(inputState.GetTextureStageState(stage, D3DTSS_ALPHAOP, &alphaOp))) return;
        if (alphaOp == D3DTOP_DISABLE) continue;
        if ((alphaOp != D3DTOP_SELECTARG1 && alphaOp != D3DTOP_SELECTARG2) ||
            FAILED(inputState.GetTextureStageState(stage,
                alphaOp == D3DTOP_SELECTARG1 ? D3DTSS_ALPHAARG1 : D3DTSS_ALPHAARG2, &alphaArgument)) ||
            alphaArgument != D3DTA_CURRENT) return;
    }
    DWORD operations[6]{};
    D3DTEXTURESTAGESTATETYPE keys[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2,
                                       D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
    for (int i = 0; i < 6; ++i)
        if (FAILED(inputState.GetTextureStageState(0, keys[i], operations + i)))
            return;
    if (mask && lighting) {
        // A dedicated luminous layer is independent of the model's diffuse lighting.
        operations[0] = D3DTOP_SELECTARG1;
        operations[1] = D3DTA_TEXTURE;
    }
    if (operations[0] < D3DTOP_SELECTARG1 || operations[0] > D3DTOP_ADD || operations[3] > D3DTOP_ADD)
        return;
    for (int i : {1, 2, 4, 5})
        if (((operations[i] & 15) > 3 && (operations[i] & 15) != 6) || operations[i] > 63)
            return;
    DWORD factor = 0xffffffff, constant = 0xffffffff, srgb = 0;
    inputState.GetRenderState(D3DRS_TEXTUREFACTOR, &factor);
    inputState.GetRenderState(D3DRS_SRGBWRITEENABLE, &srgb);
    device_->GetTextureStageState(0, D3DTSS_CONSTANT, &constant);
    auto rgba = [](DWORD packed, float *out) {
        out[0] = float((packed >> 16) & 255) / 255;
        out[1] = float((packed >> 8) & 255) / 255;
        out[2] = float(packed & 255) / 255;
        out[3] = float(packed >> 24) / 255;
    };
    float stages[4][4] = {
        {float(operations[0]), float(operations[1]), float(operations[2]), float(operations[3])},
        {float(operations[4]), float(operations[5]), 0, 0},
        {},
        {}};
    rgba(factor, stages[2]);
    rgba(constant, stages[3]);
    const uint64_t key = reinterpret_cast<uintptr_t>(base.p);
    const auto now = GetTickCount64();
    unsigned slot = 32;
    float nearest = .75f * .75f;
    // Transient vertex buffers and exact float bits are not stable light identities.
    // Native glow layers move slightly around one bulb as the billboard faces the camera.
    for (unsigned i = 0; i < 32; ++i) {
        const float distance = distanceSquared(sources_[i].anchor, &world._41);
        if (sources_[i].key == key && distance < nearest && sources_[i].active(now)) {
            slot = i; nearest = distance;
        }
    }
    if (slot != 32 && sources_[slot].frame == sourceFrame_)
        return; // One light per bulb/material, not one light per halo layer.
    // A cached bulb stays in world space even if its billboard turns or is culled.
    if (slot != 32 && sources_[slot].persistent && sources_[slot].factor == factor) {
        sources_[slot].frame = sourceFrame_;
        sources_[slot].seen = now;
        return;
    }
    if (slot == 32)
        for (unsigned i = 0; i < 32; ++i)
            if (!sources_[i].active(now)) { slot = i; break; }
    if (slot == 32) {
        float farthest = 0;
        unsigned replacement = 32;
        for (unsigned i = 0; i < 32; ++i) {
            const float distance = distanceSquared(sources_[i].anchor, eye_);
            if (distance > farthest) {farthest = distance; replacement = i;}
        }
        // Hysteresis keeps equally distant lamps from trading slots on every camera move.
        if (replacement == 32 || distanceSquared(&world._41, eye_) >= farthest * .9f)
            return;
        slot = replacement;
    }
    D3DCAPS9 caps{};
    device_->GetDeviceCaps(&caps);
    if (caps.NumSimultaneousRTs < 2 || !(caps.PrimitiveMiscCaps & D3DPMISCCAPS_MRTPOSTPIXELSHADERBLENDING) ||
        !programs())
        return;
    for (auto *t : {&emitterColor_[0], &emitterPosition_[0]})
        if (!t->make(device_, 256, 128, D3DFMT_A16B16G16R16F))
            return;
    StateGuard state(device_);
    if (!state.valid())
        return;
    state.isolateTargets();
    for (DWORD i = 1; i < 5; ++i)
        device_->SetTexture(i, nullptr);
    if (FAILED(device_->SetRenderTarget(0, emitterColor_[0].surface)) ||
        FAILED(device_->SetRenderTarget(1, emitterPosition_[0].surface)))
        return;
    if (!sourceOriginValid_ && FAILED(device_->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1, 0)))
        return;
    D3DVIEWPORT9 vp{(slot % 8) * 32, (slot / 8) * 32, 32, 32, 0, 1};
    device_->SetViewport(&vp);
    D3DRECT tile{LONG(vp.X), LONG(vp.Y), LONG(vp.X + 32), LONG(vp.Y + 32)};
    if (FAILED(device_->Clear(1, &tile, D3DCLEAR_TARGET, 0, 1, 0)))
        return;
    if (!sourceOriginValid_) {
        for (int i = 0; i < 3; ++i)
            sourceOrigin_[i] = std::round(eye_[i] / 128) * 128;
        sourceOriginValid_ = true;
    }
    world._41 -= sourceOrigin_[0];
    world._42 -= sourceOrigin_[1];
    world._43 -= sourceOrigin_[2];
    D3DMATRIX matrices[] = {world, view_, projection_};
    float flags[] = {fvf & D3DFVF_DIFFUSE ? 1.f : 0.f, 0, 0, 0},
          alpha[] = {source == D3DBLEND_SRCALPHA ? 1.f : 0.f, srgb ? 1.f : 0.f, 0, 0};
    D3DMATERIAL9 material{};
    material.Diffuse = {1, 1, 1, 1};
    device_->GetMaterial(&material);
    device_->SetVertexShader(emitterVS_);
    device_->SetPixelShader(emitterPS_);
    device_->SetVertexShaderConstantF(0, &matrices[0].m[0][0], 12);
    device_->SetVertexShaderConstantF(12, flags, 1);
    device_->SetPixelShaderConstantF(0, alpha, 1);
    device_->SetPixelShaderConstantF(1, stages[0], 4);
    device_->SetPixelShaderConstantF(10, &material.Diffuse.r, 1);
    for (auto key : {D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE,
                     D3DRS_SCISSORTESTENABLE, D3DRS_FOGENABLE, D3DRS_SRGBWRITEENABLE,
                     D3DRS_SEPARATEALPHABLENDENABLE, D3DRS_CLIPPLANEENABLE})
        device_->SetRenderState(key, FALSE);
    device_->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device_->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device_->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    device_->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
    device_->SetRenderState(D3DRS_COLORWRITEENABLE, 15);
    device_->SetRenderState(D3DRS_COLORWRITEENABLE1, 15);
    device_->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    emitterDirty_ = true;
    sources_[slot] = {};
    if (SUCCEEDED(draw())) {
        emitters_ = true;
        sources_[slot] = {key, now, sourceFrame_};
        sources_[slot].persistent = (emitterTag & 256) != 0;
        sources_[slot].mask = mask;
        sources_[slot].factor = factor;
        for (int i = 0; i < 3; ++i) sources_[slot].anchor[i] = world.m[3][i] + sourceOrigin_[i];
        ++emitterDraws_;
    }
}
void SceneFX::reduceEmitters(const Settings &) {
    if (!emitterDirty_) return;
    PointSampler sourceData(device_, 0);
    for (int i = 1; i < 4; ++i) {
        const UINT factor = i == 3 ? 2 : 4;
        for (auto *map : {emitterColor_, emitterPosition_}) {
            auto &previous = map[i - 1];
            auto &next = map[i];
            if (!next.make(device_, previous.width / factor, previous.height / factor,
                           D3DFMT_A16B16G16R16F)) {
                emitters_ = false;
                return;
            }
            float step[] = {1.f / previous.width, 1.f / previous.height, float(factor), 0};
            device_->SetPixelShaderConstantF(0, step, 1);
            if (!pass(next, sumPS_, previous.texture)) {
                emitters_ = false;
                return;
            }
        }
    }
    emitterDirty_ = false;
}
IDirect3DTexture9 *SceneFX::exposure(IDirect3DTexture9 *input, const Settings &s) {
    if (!s.adaptation) {
        for (auto &t : exposure_)
            t.clear();
        exposureTime_ = 0;
    }
    if (!s.lightingBalance) {
        for (auto &t : balance_)
            t.clear();
        balanceTime_ = 0;
    }
    if (!s.adaptation && !s.lightingBalance) {
        for (auto &t : luma_)
            t.clear();
        return nullptr;
    }
    if (!programs())
        return nullptr;
    for (UINT i = 0, size = 64; i < 4; ++i, size /= 4)
        if (!luma_[i].make(device_, size, size))
            return nullptr;
    D3DSURFACE_DESC desc{};
    input->GetLevelDesc(0, &desc);
    float step[] = {1.f / desc.Width, 1.f / desc.Height, 0, 0};
    device_->SetPixelShaderConstantF(0, step, 1);
    if (!pass(luma_[0], lumaPS_, input))
        return nullptr;
    for (int i = 1; i < 4; ++i) {
        step[0] = step[1] = 1.f / luma_[i - 1].width;
        device_->SetPixelShaderConstantF(0, step, 1);
        if (!pass(luma_[i], reducePS_, luma_[i - 1].texture))
            return nullptr;
    }
    auto adapt = [&](Target(&pair)[2], unsigned &index, ULONGLONG &time, float key, float low, float high,
                     float bright, float dark, bool initializeAtTarget) -> IDirect3DTexture9 * {
        bool initial = !pair[0].texture.p || !pair[1].texture.p || !time;
        for (auto &t : pair)
            if (!t.make(device_, 1, 1, D3DFMT_R32F))
                return nullptr;
        ULONGLONG now = GetTickCount64();
        float dt = !initial ? std::clamp((now - time) * .001f, 0.f, .25f) : .016f;
        float control[] = {key, low, high, dt}, speed[] = {bright, dark, 0, 0};
        if (initial) {
            control[3] = initializeAtTarget ? -2.f : -1.f;
            device_->SetPixelShaderConstantF(0, control, 1);
            if (!pass(pair[index], adaptPS_, luma_[3].texture))
                return nullptr;
            control[3] = dt;
        }
        device_->SetPixelShaderConstantF(0, control, 1);
        device_->SetPixelShaderConstantF(1, speed, 1);
        unsigned next = index ^ 1;
        if (!pass(pair[next], adaptPS_, luma_[3].texture, pair[index].texture))
            return nullptr;
        index = next;
        time = now;
        return pair[next].texture;
    };
    if (s.lightingBalance && !adapt(balance_, balanceIndex_, balanceTime_, 1, -12, 12, .9f, .9f, true)) {
        for (auto &t : balance_)
            t.clear();
        balanceTime_ = 0;
    }
    return s.adaptation ? adapt(exposure_, exposureIndex_, exposureTime_, s.adaptationKey, s.minEV, s.maxEV,
                                s.adaptBright, s.adaptDark, false)
                        : nullptr;
}
bool SceneFX::prepareCirrus() {
    if (cirrus_.p || cirrusFailed_)
        return cirrus_.p != nullptr;
    cirrusFailed_ = true;
    // Generate a seamless density tile once. Each octave wraps at its own grid
    // period. Box-filter the mip chain for the grazing angles near the horizon.
    constexpr unsigned size = CloudTileSize;
    Com<IDirect3DTexture9> tile;
    // D3D9Ex has no managed pool. Upload the same tile from system memory there.
    bool upload = FAILED(device_->CreateTexture(size, size, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, tile.out(), nullptr));
    if (upload && FAILED(device_->CreateTexture(size, size, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, tile.out(), nullptr)))
        return false;
    auto noise = [](unsigned x, unsigned y, unsigned period) {
        unsigned h = (x % period) + (y % period) * 257 + period * 65537;
        h = (h ^ (h >> 16)) * 0x7feb352du;
        h = (h ^ (h >> 15)) * 0x846ca68bu;
        return float(h >> 16) / 65535.f - .5f;
    };
    using Pixel = std::array<BYTE, 4>;
    std::vector<Pixel> pixels(size * size);
    // BGRA storage. Keep the red fractal field and pack three horizontal
    // slices through a seamless layer of rounded billows into G, B and A.
    constexpr int cells = 16;
    struct Puff { float x, y, height, radius; };
    Puff puffs[cells][cells];
    for (int j = 0; j < cells; ++j)
        for (int i = 0; i < cells; ++i)
            puffs[j][i] = {.5f + .86f * noise(i,j,32), .5f + .86f * noise(i,j,64),
                           .5f + .65f * noise(i,j,128), .78f + .32f * noise(i,j,256)};
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x) {
            float value = .5f, amplitude = .54f;
            for (unsigned n = 8; n <= size; n *= 2) {
                unsigned u = x * n / size, v = y * n / size;
                float a = float(x * n % size) / size, b = float(y * n % size) / size;
                a *= a * (3 - 2 * a);
                b *= b * (3 - 2 * b);
                auto row = [&](unsigned j) { return noise(u,j,n) * (1-a) + noise(u+1,j,n) * a; };
                value += amplitude * (row(v) * (1-b) + row(v+1) * b);
                amplitude *= .59f;
            }
            auto &pixel = pixels[y * size + x];
            pixel[2] = BYTE(std::clamp(value * 255.f, 0.f, 255.f));
            const float u = float(x) * cells / size, v = float(y) * cells / size;
            float layers[3]{};
            for (int j = int(v) - 1; j <= int(v) + 1; ++j)
                for (int i = int(u) - 1; i <= int(u) + 1; ++i) {
                    const auto &p = puffs[(j + cells) % cells][(i + cells) % cells];
                    const float dx = u - i - p.x, dy = v - j - p.y;
                    for (int k = 0; k < 3; ++k) {
                        const float dz = (.4f * k + .1f - p.height) * 1.28f;
                        layers[k] = std::max(layers[k], 1 - (dx*dx + dy*dy + dz*dz) / (p.radius*p.radius));
                    }
                }
            pixel[1] = BYTE(layers[0] * 255.f);
            pixel[0] = BYTE(layers[1] * 255.f);
            pixel[3] = BYTE(layers[2] * 255.f);
        }
    for (unsigned width = size, level = 0; width; width /= 2, ++level) {
        D3DLOCKED_RECT lock{};
        if (FAILED(tile->LockRect(level, &lock, nullptr, 0)))
            return false;
        for (unsigned y = 0; y < width; ++y)
            memcpy(static_cast<BYTE *>(lock.pBits) + y * lock.Pitch, pixels.data() + y * width, width * sizeof(Pixel));
        if (FAILED(tile->UnlockRect(level)))
            return false;
        for (unsigned y = 0; y < width / 2; ++y)
            for (unsigned x = 0; x < width / 2; ++x) {
                const Pixel *p = pixels.data() + 2 * (y * width + x);
                for (int c = 0; c < 4; ++c)
                    pixels[y * (width / 2) + x][c] =
                        BYTE((p[0][c] + p[1][c] + p[width][c] + p[width+1][c] + 2) / 4);
            }
    }
    if (upload) {
        Com<IDirect3DTexture9> gpu;
        if (FAILED(device_->CreateTexture(size, size, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, gpu.out(), nullptr)) ||
            FAILED(device_->UpdateTexture(tile, gpu))) return false;
        std::swap(tile.p, gpu.p);
    }
    std::swap(cirrus_.p, tile.p);
    cirrusFailed_ = false;
    return true;
}

void SceneFX::applySkySun(float *direction) const {
    if (!dynamicSky_) return;
    const auto sun = sky_cycle::sun(skyMinutes_);
    direction[0] = sun.x;
    direction[1] = sun.y;
    direction[2] = sun.z;
}

bool SceneFX::beginSky(const Settings &s, DWORD tag, bool separateStars, bool cube) {
    // Keep the native draw order, but never stack painted stars, clouds or
    // a second moon over the procedural panorama, including additive layers.
    if (dynamicSky_ && !skyState_ && s.sky &&
        (tag == sky_cycle::Moon || tag == sky_cycle::Clouds || tag == sky_cycle::Nebula)) {
        DWORD write = TRUE;
        if (FAILED(device_->GetRenderState(D3DRS_ZWRITEENABLE, &write)) || write) return false;
        auto state = std::make_unique<StateGuard>(device_);
        if (!state->valid() || FAILED(device_->SetRenderState(D3DRS_COLORWRITEENABLE, 0))) return false;
        skyState_ = std::move(state);
        return true;
    }
    if ((!s.sky && !s.snowOvercast) || (!sky_cycle::panorama(tag) && tag != sky_cycle::Clouds &&
        tag != sky_cycle::Nebula) || skyState_ || !programs())
        return false;
    D3DMATRIX m[3]{};
    if (FAILED(device_->GetTransform(D3DTS_WORLD, m)) || FAILED(device_->GetTransform(D3DTS_VIEW, m + 1)) ||
        FAILED(device_->GetTransform(D3DTS_PROJECTION, m + 2)))
        return false;
    if (std::abs(m[1]._41) + std::abs(m[1]._42) + std::abs(m[1]._43) > .001f ||
        std::abs(m[2]._34 - 1) > .001f)
        return false;
    DWORD flags = 0, coordinate = 0, stage1 = 0, lighting = 0;
    device_->GetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, &flags);
    device_->GetTextureStageState(0, D3DTSS_TEXCOORDINDEX, &coordinate);
    device_->GetTextureStageState(1, D3DTSS_COLOROP, &stage1);
    device_->GetRenderState(D3DRS_LIGHTING, &lighting);
    if ((flags != D3DTTFF_DISABLE && flags != D3DTTFF_COUNT2) || coordinate || stage1 != D3DTOP_DISABLE ||
        lighting)
        return false;
    D3DMATRIX uv{};
    if (FAILED(device_->GetTransform(D3DTS_TEXTURE0, &uv)))
        return false;
    DWORD operations[6]{};
    D3DTEXTURESTAGESTATETYPE keys[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2,
                                       D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
    for (int i = 0; i < 6; ++i)
        if (FAILED(device_->GetTextureStageState(0, keys[i], operations + i)))
            return false;
    if (operations[0] < D3DTOP_SELECTARG1 || operations[0] > D3DTOP_ADD || operations[3] > D3DTOP_ADD)
        return false;
    for (int i : {1, 2, 4, 5})
        if (((operations[i] & 15) > 3 && (operations[i] & 15) != 6) || operations[i] > 63)
            return false;
    float stages[4][4] = {
        {float(operations[0]), float(operations[1]), float(operations[2]), float(operations[3])},
        {float(operations[4]), float(operations[5]), 0, 0},
        {},
        {}};
    DWORD packed[2] = {0xffffffff, 0xffffffff};
    device_->GetRenderState(D3DRS_TEXTUREFACTOR, packed);
    device_->GetTextureStageState(0, D3DTSS_CONSTANT, packed + 1);
    for (int i = 0; i < 2; ++i) {
        for (int channel = 0; channel < 3; ++channel)
            stages[i + 2][channel] = float((packed[i] >> (16 - 8 * channel)) & 255) / 255;
        stages[i + 2][3] = float(packed[i] >> 24) / 255;
    }
    auto state = std::make_unique<StateGuard>(device_);
    if (!state->valid())
        return false;
    D3DLIGHT9 light{};
    BOOL enabled = FALSE;
    bool lit = SUCCEEDED(device_->GetLight(0, &light)) && SUCCEEDED(device_->GetLightEnable(0, &enabled)) &&
               enabled && light.Type == D3DLIGHT_DIRECTIONAL;
    DWORD fog = 0;
    device_->GetRenderState(D3DRS_FOGCOLOR, &fog);
    const float daylight = lit ? Daylight(light.Diffuse) : 1.f;
    float options[] = {s.skyStrength, s.skyHorizon, s.cloudContrast, s.sunHalo},
          kind[] = {tag == 5 ? 2.f : tag == 4 ? 1.f : 0.f,
                    1.f-daylight, s.snowOvercast ? 1.f : 0.f, ClearDayStrength(s, daylight)};
    Com<IDirect3DBaseTexture9> skyTexture;
    D3DSURFACE_DESC textureDescription{};
    if (FAILED(device_->GetTexture(0, skyTexture.out())) || !skyTexture.p ||
        skyTexture->GetType()!=D3DRTYPE_TEXTURE ||
        FAILED(static_cast<IDirect3DTexture9*>(skyTexture.p)->GetLevelDesc(0,&textureDescription)))
        return false;
    float detail[] = {1.f/textureDescription.Width,1.f/textureDescription.Height,s.skyDetail,cube?0.f:s.skyStars};
    float direction[] = {-light.Direction.x, -light.Direction.y, -light.Direction.z,
                         lit && light.Direction.y < 0 ? Daylight(light.Diffuse) : 0.f};
    float illumination[4]{};
    for (int i = 0; i < 3; ++i)
        illumination[i] = lit ? std::clamp((&light.Diffuse.r)[i], .02f, 1.f)
                              : std::clamp(float((fog >> (16 - i * 8)) & 255) / 255, .02f, 1.f);
    if (FAILED(device_->SetVertexShader(skyVS_)) || FAILED(device_->SetPixelShader(skyPS_)))
        return false;
    device_->SetVertexShaderConstantF(0, &m[0].m[0][0], 12);
    device_->SetVertexShaderConstantF(12, &uv.m[0][0], 4);
    float layout[] = {flags == D3DTTFF_COUNT2 ? 1.f : 0.f, 0, 0, 0};
    device_->SetVertexShaderConstantF(16, layout, 1);
    device_->SetPixelShaderConstantF(0, options, 1);
    device_->SetPixelShaderConstantF(1, kind, 1);
    device_->SetPixelShaderConstantF(10, &light.Diffuse.r, 1);
    device_->SetPixelShaderConstantF(11, direction, 1);
    device_->SetPixelShaderConstantF(16, illumination, 1);
    device_->SetPixelShaderConstantF(20, stages[0], 4);
    device_->SetPixelShaderConstantF(24, detail, 1);
    auto palette = sky_cycle::sample(skyMinutes_, tag == sky_cycle::Special ? 0.f : ClearDayStrength(s, 1.f));
    if (sky_cycle::panorama(tag))
        skyCycleBlend_ = palette.rows[0][3];
    else
        palette.rows[0][3] = skyCycleBlend_;
    palette.rows[3][3] = float(tag);
    device_->SetPixelShaderConstantF(25, palette.rows[0], 4);
    if (sky_cycle::panorama(tag)) {
        dynamicSky_ = palette.rows[0][3] > 0 && prepareCirrus() &&
                      (skyCyclePS_.p || SUCCEEDED(device_->CreatePixelShader(ShaderSkyCyclePS, skyCyclePS_.out()))) &&
                      SUCCEEDED(device_->SetTexture(1, cirrus_)) && SUCCEEDED(device_->SetPixelShader(skyCyclePS_));
    }
    if (dynamicSky_ && sky_cycle::panorama(tag)) {
        // A regular panorama blends with the actual scene background. The
        // reflection targets were cleared to the native fog colour instead.
        DWORD blend = FALSE, src = 0, dst = 0;
        device_->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
        device_->GetRenderState(D3DRS_SRCBLEND, &src);
        device_->GetRenderState(D3DRS_DESTBLEND, &dst);
        const bool fade = blend && src == D3DBLEND_SRCALPHA && dst == D3DBLEND_INVSRCALPHA;
        const float backdrop[] = {float((fog >> 16) & 255) / 255, float((fog >> 8) & 255) / 255,
                                  float(fog & 255) / 255, separateStars && fade ? 1.f : 0.f};
        if (FAILED(device_->SetPixelShaderConstantF(31, backdrop, 1)) ||
            FAILED(device_->SetRenderState(D3DRS_ALPHABLENDENABLE, fade && !separateStars)))
            return false;
        applySkySun(direction);
        device_->SetPixelShaderConstantF(11, direction, 1);
        const auto moon = sky_cycle::moon(skyMinutes_);
        const float celestial[] = {moon.x, moon.y, moon.z, moon.dawn};
        device_->SetPixelShaderConstantF(30, celestial, 1);
        for (auto key : {D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV})
            device_->SetSamplerState(1, key, D3DTADDRESS_WRAP);
        for (auto key : {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER})
            device_->SetSamplerState(1, key, D3DTEXF_LINEAR);
        device_->SetSamplerState(1, D3DSAMP_SRGBTEXTURE, FALSE);
        device_->SetSamplerState(1, D3DSAMP_MAXMIPLEVEL, 0);
        device_->SetSamplerState(1, D3DSAMP_MIPMAPLODBIAS, 0);
    }
    float drift[] = {cloudPhase_, dynamicSky_ ? 1.f : 0.f, separateStars ? 1.f : 0.f, cube ? 1.f : 0.f};
    device_->SetPixelShaderConstantF(29, drift, 1);
    if (s.skyDetail > 0) {
        device_->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
        device_->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
    }
    device_->SetRenderState(D3DRS_FOGENABLE, FALSE);
    if (dynamicSky_ && sky_cycle::panorama(tag) &&
        std::abs(m[2]._11) > .0001f && std::abs(m[2]._22) > .0001f) {
        // The procedural panoramas have identical RGB during a crossfade.
        // Cover the viewport once per draw without depending on the native
        // mesh or its alpha. The guard restores the stream cleared by UP.
        struct Vertex { float x, y, z; DWORD color; float u, v; };
        // D3D9 centres the first pixel at (0,0). Extend past the top
        // and left boundaries to cover all MSAA subsamples as well.
        constexpr Vertex triangle[] = {{-2, 2, .5f, ~0u, 0, 0}, {4, 2, .5f, ~0u, 0, 0},
                                       {-2, -4, .5f, ~0u, 0, 0}};
        layout[1] = 1;
        if (FAILED(device_->SetVertexShaderConstantF(16, layout, 1)) ||
            FAILED(device_->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, FALSE)) ||
            FAILED(device_->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE)) ||
            FAILED(device_->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE)) ||
            FAILED(device_->SetRenderState(D3DRS_CLIPPLANEENABLE, 0)) ||
            FAILED(device_->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, triangle, sizeof(Vertex))))
            return false;
        skyCovered_ = true;
    }
    skyState_ = std::move(state);
    skyApplied_ = true;
    return true;
}

void SceneFX::bindTerrainCloudArt(const Settings &s, IDirect3DTexture9 *source) {
    using namespace terrain_cloud_art;
    const int style = int(s.terrainCloudStyle), tint = int(s.terrainCloudTint);
    const UINT levels = source->GetLevelCount();
    if (style < 0 || style >= int(StyleCount) || tint < 0 || tint >= int(TintCount) ||
        !levels || levels > Levels)
        return;
    D3DSURFACE_DESC desc{};
    if (FAILED(source->GetLevelDesc(0, &desc)) || desc.Width != Size || desc.Height != Size ||
        (desc.Format != D3DFMT_DXT1 && desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_X8R8G8B8))
        return;

    const int index = style * int(TintCount) + tint;
    const int key = index * int(Levels) + int(levels) - 1;
    if (terrainCloudArtKey_ != key) {
        terrainCloudArtKey_ = key;
        terrainCloudArt_.out();
        terrainCloudArtBytes_ = 0;
        Com<IDirect3DTexture9> art;
        if (FAILED(device_->CreateTexture(Size, Size, levels, 0, D3DFMT_DXT1, D3DPOOL_MANAGED,
                                          art.out(), nullptr)))
            return;
        const auto *first = reinterpret_cast<const BYTE *>(Data[index]);
        const auto *data = first;
        for (UINT level = 0; level < levels; ++level) {
            const UINT rows = std::max(1u, (Size >> level) / 4);
            const UINT bytes = rows * 8;
            D3DLOCKED_RECT lock{};
            if (FAILED(art->LockRect(level, &lock, nullptr, 0)))
                return;
            for (UINT y = 0; y < rows; ++y) {
                memcpy(static_cast<BYTE *>(lock.pBits) + y * lock.Pitch, data, bytes);
                data += bytes;
            }
            if (FAILED(art->UnlockRect(level)))
                return;
        }
        std::swap(terrainCloudArt_.p, art.p);
        terrainCloudArtBytes_ = size_t(data - first);
    }
    if (terrainCloudArt_.p && SUCCEEDED(device_->SetTexture(0, terrainCloudArt_))) {
        source->AddRef();
        terrainCloudOriginal_.p = source;
    }
}

bool SceneFX::beginTerrainCloud(const Settings &s, const SurfaceDraw &draw, IDirect3DTexture9 *source) {
    if (terrainCloudActive_ || terrainCloudOriginal_.p)
        return false;
    constexpr D3DRENDERSTATETYPE keys[] = {
        D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND
    };
    DWORD state[std::size(keys)]{};
    for (size_t i = 0; i < std::size(keys); ++i)
        if (FAILED(device_->GetRenderState(keys[i], state + i)))
            return false;
    Com<IDirect3DPixelShader9> nativePS;
    if (state[0] != D3DZB_TRUE || state[1] || !state[2] || state[3] != D3DBLEND_SRCALPHA ||
        state[4] != D3DBLEND_INVSRCALPHA || FAILED(device_->GetPixelShader(nativePS.out())) || nativePS.p)
        return false;
    terrainCloudSeen_ = true;
    if (s.terrainClouds)
        bindTerrainCloudArt(s, source);
    const bool enhance = s.sky && s.skyStrength > 0;
    if (!enhance && (!s.fog || !draw.primitives))
        return false;

    constexpr D3DTEXTURESTAGESTATETYPE stageKeys[] = {
        D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2,
        D3DTSS_TEXCOORDINDEX, D3DTSS_TEXTURETRANSFORMFLAGS
    };
    DWORD stage[std::size(stageKeys)]{}, next = 0;
    for (size_t i = 0; i < std::size(stageKeys); ++i)
        if (FAILED(device_->GetTextureStageState(0, stageKeys[i], stage + i)))
            return false;
    if (FAILED(device_->GetTextureStageState(1, D3DTSS_COLOROP, &next)) || next != D3DTOP_DISABLE ||
        stage[0] != D3DTOP_SELECTARG1 || stage[1] != D3DTA_TEXTURE ||
        stage[2] < D3DTOP_SELECTARG1 || stage[2] > D3DTOP_MODULATE ||
        stage[3] > D3DTA_TFACTOR || stage[4] > D3DTA_TFACTOR || stage[5] ||
        (stage[6] != D3DTTFF_DISABLE && stage[6] != D3DTTFF_COUNT2))
        return false;

    D3DMATRIX m[4]{};
    constexpr D3DTRANSFORMSTATETYPE matrices[] = {D3DTS_WORLD, D3DTS_VIEW, D3DTS_PROJECTION, D3DTS_TEXTURE0};
    for (size_t i = 0; i < std::size(matrices); ++i)
        if (FAILED(device_->GetTransform(matrices[i], m + i)))
            return false;
    const auto &view = m[1];
    const auto &projection = m[2];
    const float farClip = projection._43 / (1.f - projection._33);
    if (std::abs(projection._34 - 1) > .001f || std::abs(projection._44) > .001f ||
        !std::isfinite(farClip) || farClip <= 1)
        return false;
    DWORD fogMode = 0, table = 0, packedFog = 0, start = 0, end = 0, range = 0;
    device_->GetRenderState(D3DRS_FOGENABLE, &terrainCloudNativeFog_);
    device_->GetRenderState(D3DRS_FOGVERTEXMODE, &fogMode);
    device_->GetRenderState(D3DRS_FOGTABLEMODE, &table);
    device_->GetRenderState(D3DRS_FOGCOLOR, &packedFog);
    device_->GetRenderState(D3DRS_FOGSTART, &start);
    device_->GetRenderState(D3DRS_FOGEND, &end);
    device_->GetRenderState(D3DRS_RANGEFOGENABLE, &range);
    if (terrainCloudNativeFog_ && (table || (fogMode != D3DFOG_NONE && fogMode != D3DFOG_LINEAR)))
        return false;

    float constants[8][4]{};
    constants[0][3] = float(stage[2]);
    constants[1][0] = float(stage[3]);
    constants[1][1] = float(stage[4]);
    DWORD factor = 0xffffffff;
    device_->GetRenderState(D3DRS_TEXTUREFACTOR, &factor);
    for (int channel = 0; channel < 3; ++channel) {
        constants[2][channel] = float((factor >> (16 - 8 * channel)) & 255) / 255;
        constants[4][channel] = -(view._41 * view.m[channel][0] + view._42 * view.m[channel][1] +
                                  view._43 * view.m[channel][2]);
        constants[5][channel] = view.m[channel][2];
        constants[6][channel] = float((packedFog >> (16 - 8 * channel)) & 255) / 255;
    }
    constants[2][3] = float(factor >> 24) / 255;
    DWORD lighting = FALSE, vertexColor = TRUE, diffuseSource = D3DMCS_COLOR1;
    device_->GetRenderState(D3DRS_LIGHTING, &lighting);
    device_->GetRenderState(D3DRS_COLORVERTEX, &vertexColor);
    device_->GetRenderState(D3DRS_DIFFUSEMATERIALSOURCE, &diffuseSource);
    constants[3][0] = -1;
    if (lighting && (!vertexColor || diffuseSource != D3DMCS_COLOR1)) {
        D3DMATERIAL9 material{};
        if (FAILED(device_->GetMaterial(&material)))
            return false;
        constants[3][0] = material.Diffuse.a;
    }
    constants[4][3] = s.skyStrength;
    constants[5][3] = farClip;
    constants[6][3] = terrainCloudNativeFog_ && fogMode == D3DFOG_LINEAR ? 1.f : 0.f;
    memcpy(&constants[7][0], &start, sizeof(start));
    memcpy(&constants[7][1], &end, sizeof(end));
    constants[7][2] = range ? 1.f : 0.f;
    constants[7][3] = s.cloudContrast;
    float layout[] = {stage[6] == D3DTTFF_COUNT2 ? 1.f : 0.f, 0, 0, 0};
    // Retain only stable native vertex buffers in the main camera. Coverage is
    // replayed against the final depth so later opaque draws still occlude it.
    if (s.fog && camera_ && draw.primitives && terrainCloudDraws_.size() < 128 &&
        !memcmp(&view, &view_, sizeof(view)) && !memcmp(&projection, &projection_, sizeof(projection))) {
        Com<IDirect3DVertexBuffer9> vertices;
        D3DVIEWPORT9 viewport{};
        UINT offset = 0, stride = 0;
        DWORD zFunc = 0, alphaTest = TRUE, stencil = TRUE, scissor = TRUE, clip = 1;
        device_->GetRenderState(D3DRS_ZFUNC, &zFunc);
        device_->GetRenderState(D3DRS_ALPHATESTENABLE, &alphaTest);
        device_->GetRenderState(D3DRS_STENCILENABLE, &stencil);
        device_->GetRenderState(D3DRS_SCISSORTESTENABLE, &scissor);
        device_->GetRenderState(D3DRS_CLIPPLANEENABLE, &clip);
        D3DVERTEXBUFFER_DESC desc{};
        if (zFunc == D3DCMP_LESSEQUAL && !alphaTest && !stencil && !scissor && !clip &&
            SUCCEEDED(device_->GetViewport(&viewport)) && !memcmp(&viewport, &viewport_, sizeof(viewport)) &&
            viewport.MinZ == 0 && viewport.MaxZ == 1 &&
            SUCCEEDED(device_->GetStreamSource(0, vertices.out(), &offset, &stride)) && vertices.p &&
            SUCCEEDED(vertices->GetDesc(&desc)) && !(desc.Usage & D3DUSAGE_DYNAMIC)) {
            auto command = std::make_unique<TerrainCloudDraw>();
            std::swap(command->vertices.p, vertices.p);
            source->AddRef();
            command->texture.p = source;
            command->geometry = draw;
            command->offset = offset;
            command->stride = stride;
            command->world = m[0];
            command->uv = m[3];
            memcpy(command->layout, layout, sizeof(layout));
            memcpy(command->material, constants, sizeof(constants));
            device_->GetRenderState(D3DRS_CULLMODE, &command->cull);
            for (size_t i = 0; i < std::size(CloudSamplers); ++i)
                device_->GetSamplerState(0, CloudSamplers[i], command->sampler + i);
            terrainCloudDraws_.push_back(std::move(command));
        }
    }
    if (!enhance)
        return false;
    if ((!skyVS_.p && FAILED(device_->CreateVertexShader(ShaderSkyVS, skyVS_.out()))) ||
        (!terrainCloudPS_.p && FAILED(device_->CreatePixelShader(ShaderTerrainCloudPS, terrainCloudPS_.out()))) ||
        FAILED(device_->GetVertexShaderConstantF(0, terrainCloudVSConstants_[0], 17)) ||
        FAILED(device_->GetPixelShaderConstantF(20, terrainCloudPSConstants_[0], 8)))
        return false;
    terrainCloudActive_ = true;
    if (FAILED(device_->SetVertexShader(skyVS_)) || FAILED(device_->SetPixelShader(terrainCloudPS_)) ||
        FAILED(device_->SetVertexShaderConstantF(0, &m[0].m[0][0], 16)) ||
        FAILED(device_->SetVertexShaderConstantF(16, layout, 1)) ||
        FAILED(device_->SetPixelShaderConstantF(20, constants[0], 8)) ||
        FAILED(device_->SetRenderState(D3DRS_FOGENABLE, FALSE))) {
        endTerrainCloud();
        return false;
    }
    skyApplied_ = true;
    return true;
}

bool SceneFX::drawTerrainCloudCoverage() {
    if (terrainCloudDraws_.empty())
        return false;
    if ((!skyVS_.p && FAILED(device_->CreateVertexShader(ShaderSkyVS, skyVS_.out()))) ||
        (!terrainCloudCoveragePS_.p &&
         FAILED(device_->CreatePixelShader(ShaderTerrainCloudCoveragePS, terrainCloudCoveragePS_.out()))) ||
        !terrainCloudCoverage_.make(device_, output_.width, output_.height))
        return false;
    StateGuard state(device_);
    if (!state.valid())
        return false;
    state.isolateTargets();
    device_->SetTexture(7, nullptr);
    if (FAILED(device_->SetRenderTarget(0, terrainCloudCoverage_.surface)) ||
        FAILED(device_->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1, 0)) ||
        FAILED(device_->SetViewport(&viewport_)) || FAILED(device_->SetFVF(0x152)) ||
        FAILED(device_->SetVertexShader(skyVS_)) || FAILED(device_->SetPixelShader(terrainCloudCoveragePS_)) ||
        FAILED(device_->SetTexture(1, depth_.texture())))
        return false;
    device_->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device_->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device_->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device_->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    device_->SetVertexShaderConstantF(4, &view_.m[0][0], 4);
    device_->SetVertexShaderConstantF(8, &projection_.m[0][0], 4);
    const float depthParameters[] = {projection_._33, projection_._43, 1.f / output_.width, 1.f / output_.height};
    const float precision[] = {1.5f * depth_.quantum() + .00000015f, 0, 0, 0};
    device_->SetPixelShaderConstantF(28, depthParameters, 1);
    device_->SetPixelShaderConstantF(29, precision, 1);
    PointSampler depthSampler(device_, 1);
    for (const auto &command : terrainCloudDraws_) {
        device_->SetVertexShaderConstantF(0, &command->world.m[0][0], 4);
        device_->SetVertexShaderConstantF(12, &command->uv.m[0][0], 4);
        device_->SetVertexShaderConstantF(16, command->layout, 1);
        device_->SetPixelShaderConstantF(20, command->material[0], 8);
        device_->SetTexture(0, command->texture);
        device_->SetRenderState(D3DRS_CULLMODE, command->cull);
        for (size_t i = 0; i < std::size(CloudSamplers); ++i)
            device_->SetSamplerState(0, CloudSamplers[i], command->sampler[i]);
        if (FAILED(device_->SetStreamSource(0, command->vertices, command->offset, command->stride)) ||
            FAILED(device_->DrawPrimitive(command->geometry.type, command->geometry.first, command->geometry.primitives)))
            return false;
    }
    return true;
}

void SceneFX::endTerrainCloud() {
    if (terrainCloudOriginal_.p) {
        device_->SetTexture(0, terrainCloudOriginal_);
        terrainCloudOriginal_.out();
    }
    if (!terrainCloudActive_)
        return;
    device_->SetVertexShader(nullptr);
    device_->SetPixelShader(nullptr);
    device_->SetVertexShaderConstantF(0, terrainCloudVSConstants_[0], 17);
    device_->SetPixelShaderConstantF(20, terrainCloudPSConstants_[0], 8);
    device_->SetRenderState(D3DRS_FOGENABLE, terrainCloudNativeFog_);
    terrainCloudActive_ = false;
}
