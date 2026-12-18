#pragma once
#include "performance/effect_buffers.hpp"
#include "performance/effect_replay.hpp"
#include "settings.hpp"
#include "draw_call.hpp"
#include "state_guard.hpp"
#include "scene_tags.hpp"
#include "understory.hpp"
#include "grass_wetlands.hpp"
#include <bcrypt.h>
#include <array>
#ifdef FENB_DIAGNOSTICS
class PipelineProbe;
#endif

// World-anchored, instanced mesh/blade geometry. The native terrain is only replayed
// into a bounded local height/coverage map; client geometry and depth stay native.
class GrassFX {
    friend struct GrassFXFixture;
#ifdef FENB_DIAGNOSTICS
    PipelineProbe *probe_=nullptr;
#endif
    IDirect3DDevice9 *device_;
    BCRYPT_ALG_HANDLE hash_=nullptr;
    Com<IDirect3DTexture9> ground_,contacts_,leafArt_,winterArt_;
    Com<IDirect3DSurface9> groundSurface_,contactSurface_,worldTarget_,worldDepth_;
    Com<IDirect3DTexture9> coverage_;
    Com<IDirect3DSurface9> coverageSurface_,coverageMS_;
    D3DSURFACE_DESC coverageDesc_{};
    bool coverageReady_=false;
    bool bindCoverage();
    Com<IDirect3DVertexShader9> captureVS_,bladeVS_,adaptedBladeVS_;
    Com<IDirect3DPixelShader9> capturePS_,bladePS_;
    Com<IDirect3DVertexDeclaration9> declaration_;
    Com<IDirect3DVertexShader9> modelVS_;
    Com<IDirect3DPixelShader9> modelPS_;
    Com<IDirect3DVertexDeclaration9> modelDeclaration_;
    struct Root { float x,z; };
    struct Band {
        std::vector<Root> roots;
        unsigned visible=0;
        Com<IDirect3DVertexBuffer9> mesh,instances;
        Com<IDirect3DIndexBuffer9> indices;
        unsigned vertices=0,triangles=0,count=0;
        float spacing=0,inner=0,outer=0,factor=1;
    };
    std::array<Band,3> bands_;
    wetlands::Cache wetlands_;
    Com<IDirect3DTexture9> marshArt_;
    Band marsh_;
    bool waterField_=false,marshFrame_=false,marshFailed_=false;
    bool prepareMarsh();
    Band snow_;
    unsigned snowSegments_=0;
    struct SnowImprint {float x=0,z=0,y=0;uint64_t stamp=0;};
    static constexpr unsigned SnowImprintCapacity=96;
    static constexpr uint64_t SnowImprintLifetime=10000;
    static constexpr float SnowImprintRadius=.9f;
    std::array<SnowImprint,SnowImprintCapacity> snowImprints_{};
    SnowImprint snowAnchor_{};
    unsigned snowImprintCount_=0;
    Com<IDirect3DVertexShader9> snowVS_;
    Com<IDirect3DPixelShader9> snowPS_;
    Com<IDirect3DTexture9> snowPressure_;
    Com<IDirect3DSurface9> snowPressureSurface_;
    Com<IDirect3DPixelShader9> snowPressurePS_;
    static constexpr unsigned SnowPressureResolution=1024;
    Com<IDirect3DVertexDeclaration9> snowDeclaration_;
    bool snowFrame_=false,snowRendered_=false,snowFailed_=false;
    struct Plant {
        Com<IDirect3DTexture9> art;
        Com<IDirect3DVertexBuffer9> vertices;
        Com<IDirect3DIndexBuffer9> indices;
        std::vector<D3DMATRIX> motion;
        UINT vertexCount=0, triangles=0, berryTriangles=0;
        size_t bytes=0;
        bool attempted=false;
    };
    std::array<Plant,std::size(understory::SpeciesList)> plants_;
    std::array<Com<IDirect3DTexture9>,understory::BushTextureCount> bushVarietyTextures_;
    bool bushVarietiesAttempted_=false;
    std::wstring plantDirectory_;
    Com<IDirect3DVertexBuffer9> plantCells_;
    Com<IDirect3DVertexShader9> plantVS_;
    Com<IDirect3DPixelShader9> plantPS_;
    Com<IDirect3DVertexDeclaration9> plantDeclaration_;
    UINT plantCellCount_=0;
    bool understoryFrame_=false, plantProgramsFailed_=false;
    struct Command {
        Com<IDirect3DVertexBuffer9> vertices;
        Com<IDirect3DIndexBuffer9> indices;
        Com<IDirect3DBaseTexture9> art,blendMap;
        SurfaceDraw draw;
        D3DMATRIX matrices[3]{};
        DWORD fvf=0,address[2][2]{};
        UINT offset=0,stride=0;
        float material[4]{};
        bool blend=false,prop=false;
        float contactMode=0;
        void clear(){vertices.out();indices.out();art.out();blendMap.out();}
    };
    std::array<Command,256> commands_;
    std::vector<Command *> pending_;
    Settings frame_;
    D3DMATRIX view_{},projection_{};
    D3DVIEWPORT9 viewport_{};
    float eye_[4]{},center_[4]{},map_[4]{},sunDirection_[4]{},sunColor_[4]{},ambient_[4]{},fog_[4]{},fogColor_[4]{};
    float plantAmbient_[4]{};
    float groundAmbient_[4]{};
    bool centered_=false;
    uint64_t worldKey_=0;
    bool fastContacts_=false;
    bool winter_=false,contactClear_=true,contactTarget_=false;
    bool flaris_=false;
    unsigned resolution_=0;
    DWORD worldSrgb_=FALSE;
    int builtQuality_=-1,builtStyle_=-1;
    float builtDensity_=0,builtDistance_=0,builtModelWidth_=0;
    bool localLightingEnabled_=true;
    bool enabled_=false,initialized_=false,started_=false,rendered_=false,clear_=true,failed_=false,checked_=false,capable_=false;
    size_t bufferBytes_=0;
    unsigned classify(IDirect3DTexture9 *);
    bool programs();
    bool createLeafArt();
    bool initialize(const Settings &);
    bool geometry();
    bool snowAllowed(const Settings &) const;
    bool prepareSnow();
    void updateSnowImprints(uint64_t now);
    bool drawSnowPressure();
    bool drawSnow(const float (&parameters)[17][4]);
    void prepareBushVarieties(IDirect3DTexture9 *baseArt);
    bool prepareUnderstory(const Settings &);
    bool drawUnderstory(float (&parameters)[17][4]);
    bool target(bool contacts=false);
    void apply(const Command &,performance::EffectReplay &,bool heightOnly=false);
    void replay(const Command &,performance::EffectReplay &);
public:
    explicit GrassFX(IDirect3DDevice9 *d, std::wstring directory={}):device_(d),plantDirectory_(std::move(directory)){}
    ~GrassFX();
    bool supported();
    bool isTerrainCloud(IDirect3DTexture9 *texture) { return classify(texture) == 8; }
    bool understoryUnavailable(const Settings &) const;
    void beginFrame(bool enabled,const float *player=nullptr,uint64_t worldKey=0,bool flaris=false,bool localLightingEnabled=true,bool fastContacts=false);
    void invalidate();
    IDirect3DTexture9 *coverage() const { return coverageReady_ ? coverage_.p : nullptr; }
    void capture(const Settings &,DrawCall,SurfaceDraw={},bool water=false);
    void flush();
    bool pending() const {return !pending_.empty();}
    bool usesBuffer(performance::EffectBufferWrite write) const {return write.touches(pending_);}
    void draw(const Settings &,bool ownScene=false,bool final=true);
    bool drawBeforeEffect(const Settings &,bool ownScene=false);
    bool replacesNativeCard(const Settings &);
    bool dormant(const Settings &s) const {
        return fastContacts_ && winter_ && !(flaris_ && s.flarisSummer) &&
               !s.grassSnow && !s.hasUnderstory() && !s.snowDrifts;
    }
    bool needsGroundDraw(DWORD kind, const Settings &s) const {
        if (!enabled_ || failed_ || dormant(s)) return false;
        if (kind==2) return true;
        if (kind==5 || kind==8 || (rendered_ && (!snowFrame_ || snowRendered_ || snowFailed_))) return false;
        if (initialized_ || s.snowDrifts) return true;
        if (kind==4) return !winter_ || s.grassSnow;
        return kind==1 || kind==3 || kind==6 || kind==7;
    }
    bool awaitingTranslucency() const {
        return started_ && !failed_ && (!rendered_ || (snowFrame_ && !snowRendered_));
    }
    void beforeTranslucency(const Settings &,bool ownScene=false);
#ifdef FENB_DIAGNOSTICS
    void probe(PipelineProbe &,bool after);
    void probeTarget(PipelineProbe *probe){probe_=probe;}
#endif
    size_t bytes() const;
};
