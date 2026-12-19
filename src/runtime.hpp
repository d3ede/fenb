#pragma once
#include "performance/effect_buffers.hpp"
#include "performance/effect_reads.hpp"
#include "settings.hpp"
#include "performance/material_states.hpp"
#include "fps_limiter.hpp"
#include "environment.hpp"
#ifdef FENB_ENGINE_OPTIMIZATIONS
#include "performance/asset_prefetch.hpp"
#endif
#include "optimization.hpp"
#include "draw_call.hpp"
#include "depth_policy.hpp"
#include "presentation_reload.hpp"
#include "updater.hpp"
struct ImGuiContext;
struct PanelBranding;
class Effects;
class WaterFX;
class SfxFX;
class MaterialFX;
class GrassFX;
class TreeFX;
class SeasonFX;
namespace skate_trail { class Renderer; }
namespace skate_particles { class Renderer; }
#ifdef FENB_DIAGNOSTICS
class PipelineProbe;
#endif

class Runtime {
  public:
    struct SceneStatus {
        bool depth, sky, sun, light;
    };
    SceneStatus sceneStatus() const;
    explicit Runtime(IDirect3DDevice9 *device);
    ~Runtime();
    void beforePresent(IDirect3DSwapChain9 *chain, DWORD flags = 0, HWND windowOverride = nullptr);
    void afterPresent(HRESULT result);
    void beforeReset();
    void afterReset(HRESULT result);
    void scene(bool begin,IUnknown* wrapped=nullptr) {
        ++performance::draws.sceneBoundaries;
        materialStates_.invalidate();
        inScene_ = begin;
        // The outer and inner proxy share the same logical material state.
        // An identical setter can be answered before staging a new effect.
        if(begin&&wrapped&&canStreamParticleFan())materialStates_.attach(wrapped);
        else materialStates_.detach();
    }
    bool inScene() const {
        return inScene_;
    }
    bool canStreamParticleFan() const {
        return streamParticleFans_ && inScene_ && !recordingStateBlock_ && !lost_;
    }
    void stateBlockApplied(const performance::RecordedStates* state=nullptr) {
        if(!state||!state->valid||!state->scalar)invalidateDrawState();
        materialStates_.restore(canStreamParticleFan()&&bypassDrawEffects()?state:nullptr);
    }
    bool matches(const performance::RecordedStates& b) const {
        return canStreamParticleFan()&&bypassDrawEffects()&&materialStates_.matches(b);
    }
    void captured(performance::RecordedStates& b) {
        ++performance::draws.captures;
        if (!canStreamParticleFan() || !bypassDrawEffects()) {
            // Capture before the first label can precede finishWorld. D3D9
            // changes values, never the recorded scalar mask. Keep the
            // mask usable but do not infer any values from the effect pass.
            if (b.valid && b.scalar) {
                for (unsigned i=0;i<b.count;++i) b.fields[i].known=false;
                b.captured=true;
            } else b.valid=false;
            return;
        }
        if(b.complete)b.valid=true;
        materialStates_.save(b);b.captured=true;
    }
    void blockCreated(performance::RecordedStates* b,D3DSTATEBLOCKTYPE type){
        if(!b)return;
        b->complete=type==D3DSBT_ALL;
        if(b->complete)captured(*b);
    }
    template<class Write, class... Args>
    HRESULT setMaterialState(Write write, Args... args) {
#ifdef FENB_ENGINE_OPTIMIZATIONS
        if (streamParticleFans_ && (recordingStateBlock_ || (inScene_ && !lost_)))
            return materialStates_.set(write,args...);
#endif
        return write();
    }
    bool recordingCommands()const{return recordingStateBlock_;}
    void recordingStateBlock(bool active,performance::RecordedStates* block=nullptr) {
        if (!streamParticleFans_) return;
        recordingStateBlock_=active;
        if(active)materialStates_.begin();
        else materialStates_.end(block);
    }
    Settings settings;
    Updater updater;
    bool updateDialog = false;
    std::string updateNotified;
    bool visible = false;
    bool compare = false;
    bool centerPanel = true;
    bool resetEditorSelection = true;
    std::array<int, 12> editorSelection{};
    int sceneSelection = 0;
    unsigned waterDraws = 0, lastWaterDraws = 0;
    int editorPage = 0;
    char profileName[128]{};
    UiText profileError = UiText::None;
    std::string selectedProfile;
    int selectedBuiltIn = -1;
    Settings selectedProfileSettings;
    UiText message = UiText::None;
    std::wstring configPath;
    double gpuBytes() const;
    PanelBranding panelBranding();
    unsigned activeMSAA() const;
    bool msaaAvailable(int samples) const;
    void nativePresentation(const D3DPRESENT_PARAMETERS &p) {
        presentation_.initialize(p, settings.msaaSamples);
    }
    HRESULT presentationResult(HRESULT result, IDirect3DSwapChain9 *chain = nullptr, DWORD flags = 0);
    HRESULT cooperativeResult(HRESULT result) const {
        return presentation_.cooperative(result);
    }
    template <class Call> HRESULT resetPresentation(D3DPRESENT_PARAMETERS *p, Call &&call) {
        if (!p || !SupportedPresentationHost())
            return call(p);
        auto adjusted = *p;
        presentation_.parameters(adjusted, settings.msaaSamples);
        auto result = WithPresentationSettings(device_, &adjusted, settings, std::forward<Call>(call));
        if (SUCCEEDED(result))
            *p = adjusted;
        return result;
    }
    void save();
    void closeForUpdate();
    void reload();
    void settingsChanged();
    bool fpsUnlockSupported() {
        return fpsLimiter_.supported();
    }
    bool animationSupported() { return optimization_.animationSupported(); }
    bool backgroundActivitySupported() { return fpsLimiter_.backgroundSupported(); }
    bool environmentSupported() { return environment_.supported(); }
    bool grassSupported();
    bool understoryUnavailable() const;
    float environmentMinutes() const { return environment_.minutes(settings); }
    void beforeDraw(UINT primitives = 0, UINT vertices = 0);
    // Keep tracking world/HUD boundaries even with the master switch off.
    // A hotkey can change the switch inside a frame. Once an effect could
    // have started, retain all normal teardown paths until the next reset.
    bool directCharacters() const;
    bool rejectNative(const SurfaceDraw &draw) const;
    bool directMesh(SurfaceDraw geometry, bool &prop);
    HRESULT drawProp(SurfaceDraw geometry);
    bool bypassDrawEffects() const {
#ifdef FENB_DIAGNOSTICS
        return false;
#else
        if (!settings.enabled) return !effectsSeen_;
        // Screen-space shadows no longer need to replay programmable meshes.
        if (vertexShaderActive_ && shaderKnown_ && directCharacters()) return true;
        // finishWorld has already resolved depth and post-processing. Only
        // pretransformed vertices qualify. A preview, an unknown block or a
        // late XYZ particle still goes through the normal effects path.
        return hudStarted_ && canStreamParticleFan() && shaderKnown_ && !vertexShaderActive_ &&
               fvfKnown_ && (drawFVF_ & D3DFVF_POSITION_MASK)==D3DFVF_XYZRHW;
#endif
    }
    // Only the single-threaded submission proxy can open a run. Every
    // unrelated COM call (including getters and resource writes) closes it.
    inline static thread_local Runtime *fanOwner = nullptr;
    static void finishFans();
    bool batchingTrail() const;
    bool sameFanTexture(IDirect3DBaseTexture9 *texture) const;
    bool sameFanStream(IDirect3DVertexBuffer9 *stream) const;
    bool drawFan(HRESULT &result);
    // Between adjacent qualified fans only two native writes may occur.
    // The effect reads both values directly and publishes the last pair on
    // the first observable operation, even when that operation is a getter.
    void fanWorld(const D3DMATRIX &matrix) { fanWorld_=matrix; haveFanWorld_=true; }
    void fanTint(DWORD value) { fanTint_=value; haveFanTint_=true; }
    bool shareEffectReads() const {
        return settings.enabled && canStreamParticleFan() && !hudStarted_ && !compare &&
               shaderKnown_ && (vertexShaderActive_ ? settings.shadowsActive() :
                   (fvfKnown_ && (drawFVF_==0x112 || drawFVF_==0x212 || drawFVF_==0x142 || drawFVF_==0x102)));
    }
    void targetCleared(DWORD flags, DWORD rectangles);
    void environmentDraw(D3DPRIMITIVETYPE type, UINT start, UINT count);
    bool beforeWaterDraw(UINT upStride, DrawCall,ParticleDraw={});
    void afterWaterDraw(bool up = false, bool indexed = false);
    void emitterDraw(DrawCall, SurfaceDraw = {});
    void surfaceBarrier(performance::EffectBufferWrite write={});
    void drawFVF(DWORD value) {
        drawFVF_ = value;
        fvfKnown_ = true;
    }
    void drawDeclaration() {
        // SetVertexDeclaration changes the vertex layout only. A full
        // invalidation discards the VS and target just before every mesh.
        fvfKnown_ = false;
    }
    void drawShader(bool active) {
        vertexShaderActive_ = active;
        shaderKnown_ = true;
    }
    void drawTarget(DWORD index, IDirect3DSurface9 *target) {
        if (index == 0) {
            drawTarget_ = target;
            targetKnown_ = true;
        }
    }
    void invalidateDrawState() {
        fvfKnown_ = shaderKnown_ = targetKnown_ = false;
    }
#ifdef FENB_DIAGNOSTICS
    void requestCapture();
    void captureDraw(const char *api, UINT type, UINT primitives, UINT vertices, UINT stride = 0,
                     const void *up = nullptr, UINT first=0);
#endif
    bool pendingSave() const {
        return dirty_;
    }
    bool shopOptimizationSupported() { return optimization_.supported(); }
    bool nativeEffectOptimizationSupported() { return optimization_.effectsSupported(); }
    bool petEffectOptimizationSupported() { return optimization_.petEffectsSupported(); }
    bool actorVisibilitySupported() { return optimization_.actorVisibilitySupported(); }
    float actorDistanceMaximum() { return optimization_.actorDistanceMaximum(); }

  private:
    static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    bool attachWindow(HWND window);
    bool initUI();
    void updateCursor(bool custom);
    void publishPanel(bool attached);
    void recognizeProfile();
    void invalidate();
    void resetFrame(bool backbufferClear = false);
    void finishWorld();
    IDirect3DDevice9 *device_; // borrowed: owner destroys Runtime before releasing the real device
    std::unique_ptr<Effects> effects_;
    std::unique_ptr<WaterFX> water_;
    std::unique_ptr<SfxFX> sfx_;
    std::unique_ptr<MaterialFX> materials_;
    std::unique_ptr<GrassFX> grass_;
    std::unique_ptr<TreeFX> trees_;
    std::unique_ptr<SeasonFX> season_;
    std::unique_ptr<skate_trail::Renderer> skateTrail_;
    std::unique_ptr<skate_particles::Renderer> skateParticles_;
    FpsLimiter fpsLimiter_;
    Environment environment_;
    uint64_t windWorld_ = 0;
    float desertWind_ = 0;
    bool desertHaze_ = false;
    void observeDesertHaze();
    bool replaceSandDraw();
    Optimization optimization_;
    PresentationReload presentation_;
#ifdef FENB_DIAGNOSTICS
    std::unique_ptr<PipelineProbe> probe_;
    ULONGLONG captureDeadline_ = 0;
#endif
    ImGuiContext *context_ = nullptr;
    Com<IDirect3DTexture9> panelLogo_;
    HWND window_ = nullptr;
    HCURSOR nativeCursor_ = nullptr; // borrowed; the client owns its cursor resource
    bool cursorHidden_ = false;
    unsigned cursorHideCalls_ = 0;
    bool lost_ = false, inScene_ = false, subclassed_ = false;
    void applyEngineSwitch();
    bool fastFrame_ = false;
    bool engineCapable_ = false, streamParticleFans_ = false, recordingStateBlock_ = false;
    std::recursive_mutex mutex_;
    bool forwardedKeys_[256]{};
    bool hotkeyHeld_ = false;
    bool effectsHotkeyHeld_ = false;
    bool suppressEnterChar_ = false;
    DWORD lastConfigCheck_ = 0;
    FILETIME configTime_{};
    bool dirty_ = false, saveFailed_ = false;
    DWORD lastEdit_ = 0, lastSaveAttempt_ = 0;
    IDirect3DSurface9 *sceneBackbuffer_ = nullptr;
    IDirect3DSurface9 *drawTarget_ = nullptr; // borrowed from current native binding
    DWORD drawFVF_ = 0;
    D3DMATRIX fanWorld_{};
    DWORD fanTint_=0;
    bool haveFanWorld_=false, haveFanTint_=false;
    bool fvfKnown_ = false, shaderKnown_ = false, targetKnown_ = false, vertexShaderActive_ = false;
    bool sawWorld_ = false, hudStarted_ = false, sawScreenSpace_ = false;
    bool effectsSeen_ = true;
    bool flaris_ = false;
    performance::MaterialStates materialStates_;
#ifdef FENB_ENGINE_OPTIMIZATIONS
    performance::assets::Cache assetCache_;
#endif
};
void DrawPanel(Runtime &runtime);
