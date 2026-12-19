#pragma once
#include "performance/effect_reads.hpp"
#include "performance/effect_stats.hpp"
#include "settings.hpp"
#include "character_light.hpp"
#include "scene_tags.hpp"
#include "performance/engine_switch.hpp"
#include "generated/sfx_catalog.hpp"
#include <generated/sfx_shaders.hpp>
#include <bcrypt.h>
#include <cstring>
#include "refinement_trail.hpp"
#include "particle_buffer.hpp"
#include "particle_coverage.hpp"
#include "refinement_state.hpp"
#include "performance/sprite_run.hpp"
#include "water_wake.hpp"
#ifdef FENB_FRAME_LAB
#include "trail_timing.hpp"
#define FENB_TRAIL_SCOPE(name) trail_timing::Timer timer##name(trail_timing::name)
#else
#define FENB_TRAIL_SCOPE(name)
#endif

// Material styling plus scoped reconstruction of recognized native refinement trails.
class SfxFX {
    friend struct SfxFXFixture;
    IDirect3DDevice9 *device_;
    ParticleCoverage coverage_;
    Com<IDirect3DPixelShader9> coveragePS_;
    BCRYPT_ALG_HANDLE hash_ = nullptr;
    Com<IDirect3DVertexShader9> vs_;
    Com<IDirect3DPixelShader9> ps_, elementPS_, auraPS_, refinementPS_, cloudPS_;
    Com<IDirect3DVertexShader9> wakeVS_;
    Com<IDirect3DPixelShader9> wakePS_;
    water_wake::Motion wakeMotion_;
    water_wake::Contact wakeContact_;
    bool spray_ = false;
    bool captured_=false;
    Com<IDirect3DTexture9> trailArt_;
    std::vector<refinement_trail::Puff> trailPuffs_;
    std::vector<refinement_trail::Vertex> trailVertices_;
    native_refinement::Context *trailContext_=nullptr;
    struct TrailMotion {
        uintptr_t model=0;
        ULONGLONG used=0;
        refinement_trail::MotionPath path;
    };
    std::array<TrailMotion,128> trailMotion_{};
    bool rememberTrailMotion_=false;
    float trailConstants_[11][4]{};
    DWORD trailSource_=D3DBLEND_SRCALPHA;
    refinement_trail::FanCorners trailCorners_;
    bool trailRange_=false, trailShadows_=false;
    float trailLift_=0;
    // Only Runtime's validated fan window may extend a command batch.
    // Model ownership always ends at the original boundary. Only finished
    // triangles and the reference-counted texture survive it.
    bool batchTrail_=false,betweenTrails_=false;
    std::vector<refinement_trail::Vertex> pendingTrails_;
    void finishTrail(bool modelEnd=false) {
        if(!trailContext_)return;
        FENB_TRAIL_SCOPE(Finish);
        const bool defer=modelEnd && batchTrail_ && captured_ && trailCorners_.valid &&
                         fan_.texture && fan_.texture==trailArt_.p && fan_.material==7;
        if(!defer && captured_)fan_.texture=nullptr;
        refinement_trail::Vec origin{trailContext_->origin[0],trailContext_->origin[1],trailContext_->origin[2]};
        std::span<const refinement_trail::Vec> motion;
        if(rememberTrailMotion_&&trailContext_->hasOrigin) {
            const auto key=reinterpret_cast<uintptr_t>(trailContext_->model);
            constexpr size_t bucketSize=4;
            const size_t start=((key>>4)^(key>>11))%(trailMotion_.size()/bucketSize)*bucketSize;
            auto *entry=&trailMotion_[start];
            for(size_t i=start;i<start+bucketSize;++i) {
                auto &candidate=trailMotion_[i];
                if(candidate.model==key){entry=&candidate;break;}
                if(candidate.used<entry->used)entry=&candidate;
            }
            if(entry->model!=key)*entry={key,0,{}};
            entry->used=GetTickCount64();
            motion=entry->path.observe(origin,entry->used);
        }
        {
            FENB_TRAIL_SCOPE(Mesh);
            refinement_trail::mesh(trailPuffs_,view_,trailVertices_,
                                   trailContext_->hasOrigin?&origin:nullptr,true,trailLift_,motion);
        }
        trailContext_=nullptr;
        trailPuffs_.clear();
        if(pendingTrails_.size()+trailVertices_.size()>refinement_trail::MaxVertices)flushTrails();
        if(defer || !pendingTrails_.empty()){
            if(pendingTrails_.capacity()<refinement_trail::MaxVertices)
                pendingTrails_.reserve(refinement_trail::MaxVertices);
            pendingTrails_.insert(pendingTrails_.end(),trailVertices_.begin(),trailVertices_.end());
            if(!defer)flushTrails();
        }else submitTrail(trailVertices_);
        trailVertices_.clear();
        betweenTrails_=defer;
        if(!defer){trailArt_.out();trailLift_=0;}
    }
    void flushTrails(){
        if(!pendingTrails_.empty())submitTrail(pendingTrails_);
        pendingTrails_.clear();
    }
    void submitTrail(const std::vector<refinement_trail::Vertex> &vertices){
        if(vertices.empty())return;
        FENB_TRAIL_SCOPE(Submit);
        RefinementState state(device_);
        if(state.valid()) {
            D3DMATRIX identity{};identity._11=identity._22=identity._33=identity._44=1;
            float layout[]={1,0,trailRange_?1.f:0.f,0};
            device_->SetFVF(0x142);device_->SetVertexShader(vs_);device_->SetPixelShader(cloudPS_);
            device_->SetTexture(0,trailArt_);
            device_->SetVertexShaderConstantF(0,&projection_.m[0][0],4);
            device_->SetVertexShaderConstantF(4,&identity.m[0][0],4);
            device_->SetVertexShaderConstantF(8,&identity.m[0][0],4);
            device_->SetVertexShaderConstantF(12,layout,1);
            device_->SetPixelShaderConstantF(0,trailConstants_[0],11);
            device_->SetViewport(&viewport_);
            device_->SetRenderState(D3DRS_FOGENABLE,FALSE);
            device_->SetRenderState(D3DRS_ZENABLE,TRUE);device_->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
            device_->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);device_->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
            device_->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
            const bool daylight=trailConstants_[10][3]>0;
            device_->SetRenderState(D3DRS_SRCBLEND,daylight?D3DBLEND_ONE:trailSource_);
            device_->SetRenderState(D3DRS_DESTBLEND,daylight?D3DBLEND_INVSRCALPHA:D3DBLEND_ONE);
            device_->SetRenderState(D3DRS_BLENDOP,D3DBLENDOP_ADD);device_->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE,FALSE);
            FENB_TRAIL_SCOPE(Draw);
            auto draw=[&] {
                return device_->DrawPrimitiveUP(D3DPT_TRIANGLELIST,UINT(vertices.size()/3),vertices.data(),sizeof(refinement_trail::Vertex));
            };
            if(SUCCEEDED(draw()) && daylight && trailShadows_){
                // Save the visible opacity of the assembled ribbon. Its depth
                // belongs to the ground when ShadowFX later resolves lighting.
                Com<IDirect3DSurface9> world;
                if(SUCCEEDED(device_->GetRenderTarget(0,world.out())) && coverage_.available(world))
                    coverage_.replay(world,draw,true);
            }
        }
    }
    bool captureTrail(ParticleDraw draw,DWORD fvf,const D3DMATRIX &world,
                      IDirect3DTexture9 *texture,const float c[11][4],DWORD src,DWORD dst) {
        FENB_TRAIL_SCOPE(Capture);
        auto *context=native_refinement::current;
        if(!context||!context->model||dst!=D3DBLEND_ONE||
           (trailContext_&&trailContext_!=context)||(context->consumer&&context->consumer!=this)||
           draw.primitives>512)return false;
        if(c[1][0]<2||c[1][0]>6||c[1][3]<2||c[1][3]>6)return false;
        for(float arg:{c[1][1],c[1][2],c[2][0],c[2][1]})if(arg<0||arg>6||arg==4||arg==5)return false;
        if(!cloudPS_.p&&FAILED(device_->CreatePixelShader(ShaderRefinementCloudPS,cloudPS_.out())))return false;
        if(trailPuffs_.capacity()<256)trailPuffs_.reserve(256);
        if(trailVertices_.capacity()<refinement_trail::MaxVertices)trailVertices_.reserve(refinement_trail::MaxVertices);
        particle_buffer::Snapshot snapshot;
        if(!draw.data&&!particle_buffer::read(device_,draw.buffered,draw,snapshot))return false;
        // Flush bounded chunks instead of returning to native flame strips when
        // one model or a crowded frame contains many recognized particles.
        if(trailPuffs_.size()+draw.primitives/2>256||
           (trailArt_.p&&(trailArt_.p!=texture||trailSource_!=src)))finishTrail();
        const size_t before=trailPuffs_.size();
        auto *cache=(!draw.indices && fvf==0x102 && draw.type==D3DPT_TRIANGLEFAN &&
                     c[1][0]==D3DTOP_SELECTARG1 && c[1][1]==D3DTA_TEXTURE &&
                     c[1][3]==D3DTOP_MODULATE && c[2][0]==D3DTA_TEXTURE && c[2][1]==D3DTA_TFACTOR)
                    ? &trailCorners_ : nullptr;
        trailCorners_.valid=false;
        if(!refinement_trail::extract(draw,fvf,world,{1,1,1,1},trailPuffs_,cache))return false;
        auto operation=[](float op,float a,float b){return std::clamp(op<2.5f?a:op<3.5f?b:a*b*(op>5.5f?4:op>4.5f?2:1),0.f,1.f);};
        for(size_t i=before;i<trailPuffs_.size();++i){
            auto &color=trailPuffs_[i].color;const auto diffuse=color;
            auto arg=[&](float value,int channel){return value==2?1.f:value==3?c[3][channel]:value==6?c[4][channel]:diffuse[channel];};
            for(int channel=0;channel<3;++channel)color[channel]=operation(c[1][0],arg(c[1][1],channel),arg(c[1][2],channel));
            color[3]=operation(c[1][3],arg(c[2][0],3),arg(c[2][1],3));
        }
        if(!trailContext_){
            trailContext_=context;context->consumer=this;
            context->finish=[](void *owner){static_cast<SfxFX *>(owner)->finishTrail(true);};
            texture->AddRef();trailArt_.p=texture;trailSource_=src;
            DWORD range=0;device_->GetRenderState(D3DRS_RANGEFOGENABLE,&range);trailRange_=range!=0;
            std::memcpy(trailConstants_,c,sizeof(trailConstants_));
        }
        return true;
    }
    std::vector<refinement_trail::Puff> lightPuffs_;
    void sampleGlow(CharacterLight &light, ParticleDraw draw, DWORD fvf, const D3DMATRIX &worldView,
                    IDirect3DTexture9 *texture, const float c[][4], const Settings &s, unsigned kind) {
        particle_buffer::Snapshot snapshot;
        FENB_TRAIL_SCOPE(Glow);
        const auto buffered = draw.buffered;
        lightPuffs_.clear();
        const bool fan = !buffered.indexed && !buffered.first && buffered.primitives == 2 &&
                         buffered.type == D3DPT_TRIANGLEFAN;
        // The native armor fan carries only XYZ and UVs. Its corners rotate
        // with the camera. Use the emitter transform even on a readable upload.
        const bool armorFan = kind==7 && fvf==0x102 && fan;
        if (armorFan || (!draw.data && !particle_buffer::read(device_, buffered, draw, snapshot)) ||
            !refinement_trail::extract(draw, fvf, worldView, {1,1,1,1}, lightPuffs_)) {
            // Native XYZ/TEX1 fans have no vertex tint. The world matrix
            // places the emitter even when its WRITEONLY upload was missed
            // or cropped UVs prevent reconstructing the full trail quad.
            const bool ribbon = kind == 9 && draw.data && draw.type == D3DPT_TRIANGLESTRIP &&
                                draw.primitives == 40 && draw.stride == 20;
            if (fvf != 0x102 || (!fan && !ribbon)) return;
            refinement_trail::Puff anchor{};
            anchor.position = {worldView._41, worldView._42, worldView._43};
            if (!refinement_trail::finite(anchor.position)) return;
            anchor.color = {1,1,1,1};
            lightPuffs_.push_back(anchor);
        }
        DWORD tag = 0xffffff, bytes = sizeof(tag);
        texture->GetPrivateData(GlowTag, &tag, &bytes);
        for (const auto &p : lightPuffs_) {
            auto position = p.position;
            const auto *context = native_refinement::current;
            if (kind==7 && context && context->hasOrigin) {
                const auto *o = context->origin;
                const auto head = refinement_trail::transform({o[0],o[1],o[2]},view_);
                // Ignore old trail particles left far behind a moving actor.
                if (refinement_trail::finite(head)) {
                    if (refinement_trail::length(head-position)>=4.f) continue;
                    position=head;
                }
            }
            if (position.z <= 0) continue;
            auto stage = [&](int i, float op, float a, float b) {
                auto arg = [&](int key) {
                    const float art = i == 3 ? 1.f : float((tag >> (16-8*i)) & 255) / 255;
                    float value = (key&15)==2 ? art : (key&15)==3 ? c[3][i] :
                                  (key&15)==6 ? c[4][i] : p.color[i];
                    return key & D3DTA_COMPLEMENT ? 1.f-value : value;
                };
                const float x = arg(int(a)), y = arg(int(b));
                return std::clamp(op==2 ? x : op==3 ? y : op==7 ? x+y :
                                  x*y*(op==6 ? 4 : op==5 ? 2 : 1), 0.f, 1.f);
            };
            float rgb[3];
            for (int i=0;i<3;++i) rgb[i]=stage(i,c[1][0],c[1][1],c[1][2]);
            const float peak = std::max({rgb[0],rgb[1],rgb[2]});
            const float fade = c[2][2] && c[1][3]>1 ? stage(3,c[1][3],c[2][0],c[2][1]) : 1.f;
            const unsigned tier = tag >> 24;
            const float level = tier ? float(10+tier) : 20.f*peak;
            const float power = CharacterLight::intensity(level,s.sfxAura)*fade*(tier ? peak : 1.f);
            if (power <= light.power || peak <= 0) continue;
            light = {{position.x,position.y,position.z}, {}, power, kind == 7 ? 7u : 8u,
                     kind == 9 || kind == 10};
            for (int i=0;i<3;++i)
                light.color[i] = c[10][2] ? c[7][i] : rgb[i]/peak;
        }
    }
    Com<IDirect3DTexture9> background_;
    Com<IDirect3DSurface9> backgroundSurface_;
    UINT width_ = 0, height_ = 0;
    bool camera_ = false, snapshot_ = false, used_ = false;
    unsigned draws_ = 0;
    struct FanState {
        D3DMATRIX view,projection;
        float c[11][4];
        unsigned material;
        bool lights;
        bool dedicated, gradedModel;
        IDirect3DTexture9 *texture=nullptr; // bound at stage 0 until the next proxy boundary
    } fan_{};
    Com<IDirect3DVertexBuffer9> savedFan_, gpuFan_;
    performance::SpriteRun sprites_;
    particle_buffer::Snapshot gpuData_;
    bool attemptedFan_ = false, skipFan_ = false;

    // Vertex shaders bypass drawSystemFan's fixed-function upload. Repeated
    // SYSTEMMEM draws otherwise make the driver stage the same 80 bytes on
    // every sprite. Keep one managed copy, never read the WRITEONLY source,
    // and restore the original stream before the next observable command.
    void bindFan() {
        auto &stats = performance::fanStats;
        ++stats.sfxChecks;
        particle_buffer::Snapshot data;
        DWORD bytes=sizeof(data);
        UINT off=0,stride=0,freq=0;
        Com<IDirect3DVertexBuffer9> stream;
        D3DVERTEXBUFFER_DESC desc{};
        if(FAILED(device_->GetStreamSource(0,stream.out(),&off,&stride))|| !stream.p || off || stride!=20 ||
           FAILED(stream->GetDesc(&desc))||desc.FVF!=0x102||desc.Size!=80||
           desc.Usage!=D3DUSAGE_WRITEONLY)return;
        if(desc.Pool==D3DPOOL_MANAGED) ++stats.managed;
        if(desc.Pool!=D3DPOOL_SYSTEMMEM)return;
        ++stats.system;
        if(skipFan_ || FAILED(device_->GetStreamSourceFreq(0,&freq))||freq!=1||
           FAILED(stream->GetPrivateData(particle_buffer::Tag,&data,&bytes))||
           bytes!=sizeof(data)||data.size!=80)return;
        if(!gpuFan_.p || memcmp(data.bytes.data(),gpuData_.bytes.data(),80)){
            // Alternating or mutable uploads must not cause allocation churn.
            // At most one creation per frame. A rejected pool (e.g. 9Ex)
            // falls back to native submissions until device invalidation.
            if(attemptedFan_)return;
            attemptedFan_=skipFan_=true;
            Com<IDirect3DVertexBuffer9> copy;
            void *dest=nullptr;
            if(FAILED(device_->CreateVertexBuffer(80,D3DUSAGE_WRITEONLY,0x102,D3DPOOL_MANAGED,copy.out(),nullptr))||
               FAILED(copy->Lock(0,80,&dest,0)))return;
            memcpy(dest,data.bytes.data(),80);
            if(FAILED(copy->Unlock()))return;
            *gpuFan_.out()=copy.p;
            copy.p=nullptr;
            gpuData_=data;
            skipFan_=false;
            ++stats.uploads;
        }
        if(SUCCEEDED(device_->SetStreamSource(0,gpuFan_,0,20))){
            ++stats.mirrored;
            *savedFan_.out()=stream.p;
            stream.p=nullptr;
        }
    }
    static void unpack(DWORD value,float *out) {
        for(int i=0;i<3;++i) out[i]=float((value>>(16-i*8))&255)/255;
        out[3]=float(value>>24)/255;
    }
    D3DMATRIX view_{}, projection_{};
    D3DVIEWPORT9 viewport_{};
    // Coverage restores its own targets. Material replacement saves only the states it changes.
    // A full D3DSBT_ALL block per particle restores render targets and stalls the driver.
    bool active_ = false, wakeState_ = false;
    float savedVertex_[13][4]{}, savedPixel_[11][4]{};
    bool compactState_=false;
    DWORD savedFog_ = 0, savedFilters_[2]{}, savedWakeSampler_[4]{}, savedDestination_ = 0;
    DWORD elementSource_ = 0;
    Com<IDirect3DBaseTexture9> savedTexture_;
    static constexpr D3DSAMPLERSTATETYPE filters_[] = {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER};
    static constexpr D3DSAMPLERSTATETYPE wakeSampler_[] = {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER,
                                                           D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV};
    bool saveState(bool wake) {
        if (FAILED(device_->GetVertexShaderConstantF(0, savedVertex_[0], 13)) ||
            FAILED(device_->GetPixelShaderConstantF(0, savedPixel_[0], 11)) ||
            FAILED(device_->GetRenderState(D3DRS_FOGENABLE, &savedFog_)))
            return false;
        for (int i = 0; i < 2; ++i)
            if (FAILED(device_->GetSamplerState(0, filters_[i], savedFilters_ + i)))
                return false;
        if (wake) {
            if (FAILED(device_->GetTexture(1, savedTexture_.out())) ||
                FAILED(device_->GetRenderState(D3DRS_DESTBLEND, &savedDestination_)))
                return false;
            for (int i = 0; i < 4; ++i)
                if (FAILED(device_->GetSamplerState(1, wakeSampler_[i], savedWakeSampler_ + i))) {
                    savedTexture_.out();
                    return false;
                }
        }
        wakeState_ = wake;
        active_ = true;
        return true;
    }
    static D3DMATRIX multiply(const D3DMATRIX &a, const D3DMATRIX &b) {
        D3DMATRIX result{};
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                for (int k = 0; k < 4; ++k)
                    result.m[r][c] += a.m[r][k] * b.m[k][c];
        return result;
    }
    unsigned classify(IDirect3DTexture9 *texture) {
        DWORD kind = 0, size = 4;
        if (SUCCEEDED(texture->GetPrivateData(SfxTag, &kind, &size)) && size == 4)
            return kind == 4 ? 0 : kind;
        D3DSURFACE_DESC desc{};
        if (FAILED(texture->GetLevelDesc(0, &desc)) || desc.Pool != D3DPOOL_MANAGED || desc.Usage)
            return 0;
        UINT rows = 0, bytes = 0;
        if (desc.Format == D3DFMT_A8R8G8B8 || desc.Format == D3DFMT_X8R8G8B8) {
            rows = desc.Height;
            bytes = desc.Width * 4;
        } else if (desc.Format == D3DFMT_A1R5G5B5 || desc.Format == D3DFMT_A4R4G4B4) {
            rows = desc.Height;
            bytes = desc.Width * 2;
        } else if (desc.Format == D3DFMT_DXT1 || desc.Format == D3DFMT_DXT3 || desc.Format == D3DFMT_DXT5) {
            rows = (desc.Height + 3) / 4;
            bytes = (desc.Width + 3) / 4 * (desc.Format == D3DFMT_DXT1 ? 8 : 16);
        } else {
            kind = 4;
            texture->SetPrivateData(SfxTag, &kind, 4, 0);
            return 0;
        }
        if (!hash_)
            BCryptOpenAlgorithmProvider(&hash_, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
        D3DLOCKED_RECT lock{};
        if (!hash_ || FAILED(texture->LockRect(0, &lock, nullptr, D3DLOCK_READONLY)))
            return 0;
        BCRYPT_HASH_HANDLE hash = nullptr;
        unsigned char digest[32]{};
        bool ok = BCryptCreateHash(hash_, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
        for (UINT row = 0; ok && row < rows; ++row)
            ok = BCryptHashData(hash, (PUCHAR)lock.pBits + row * lock.Pitch, bytes, 0) >= 0;
        ok = ok && BCryptFinishHash(hash, digest, 32, 0) >= 0;
        if (hash)
            BCryptDestroyHash(hash);
        texture->UnlockRect(0);
        if (!ok)
            return 0;
        size_t lo = 0, hi = sizeof(SfxIdentities) / sizeof(SfxIdentities[0]);
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (memcmp(SfxIdentities[mid].hash, digest, 32) < 0)
                lo = mid + 1;
            else
                hi = mid;
        }
        kind = lo < sizeof(SfxIdentities) / sizeof(SfxIdentities[0]) &&
                       !memcmp(SfxIdentities[lo].hash, digest, 32)
                   ? SfxIdentities[lo].kind
                   : 4;
        // Bahara_Sand_01 and sfx_Bahara_Sand_01 share both level-zero images.
        // Never treat the generic smoke texture used by several skills as sand.
        static constexpr BYTE sandBGRA[] = {
            0x02,0xc4,0x17,0x96,0xde,0x2e,0x24,0xdc,0x31,0x9a,0xa1,0x2f,0x8b,0x0b,0x9f,0xed,
            0xcd,0x4f,0xd0,0x6c,0xe3,0x12,0x4f,0xd0,0x1e,0x90,0xbc,0xef,0xd3,0x5a,0x79,0xa8};
        static constexpr BYTE sandDXT[] = {
            0x51,0x5a,0x25,0x29,0x56,0xf5,0x7b,0xae,0xe4,0x1a,0xc9,0xff,0x19,0x0d,0x8a,0xa7,
            0xe2,0x39,0xe7,0x8d,0xb9,0x4e,0xaf,0xa6,0x3f,0xd1,0x0a,0xb5,0xec,0xbe,0xdd,0x8b};
        if (!memcmp(digest, sandBGRA, 32) || !memcmp(digest, sandDXT, 32))
            texture->SetPrivateData(SandTag, &kind, 4, 0);
        if (kind >= 7 && kind <= 10)
            texture->SetPrivateData(GlowTag, &SfxIdentities[lo].glow, sizeof(DWORD), 0);
        texture->SetPrivateData(SfxTag, &kind, 4, 0);
        return kind == 4 ? 0 : kind;
    }

  public:
    bool sandTexture(IDirect3DTexture9 *texture) {
        D3DSURFACE_DESC d{};
        if (FAILED(texture->GetLevelDesc(0, &d)) || d.Width != 128 || d.Height != 128)
            return false;
        classify(texture);
        DWORD tag = 0, bytes = sizeof(tag);
        return SUCCEEDED(texture->GetPrivateData(SandTag, &tag, &bytes));
    }
    explicit SfxFX(IDirect3DDevice9 *d) : device_(d),coverage_(d) {
#ifdef FENB_FRAME_LAB
        trail_timing::stats.init();
#endif
    }
    ~SfxFX() {
#ifdef FENB_FRAME_LAB
        trail_timing::stats.report();
#endif
        native_refinement::request(this,false);
        invalidate();
        if (hash_)
            BCryptCloseAlgorithmProvider(hash_, 0);
    }
    void invalidate() {
        spray_=false;
        end();
        coverage_.reset();
        coveragePS_.out();
        gpuFan_.out();
        sprites_.reset();
        skipFan_=attemptedFan_=false;
        wakeVS_.out();
        wakePS_.out();
        wakeMotion_={};
        vs_.out();
        ps_.out();
        elementPS_.out();
        auraPS_.out();
        refinementPS_.out();
        cloudPS_.out();trailArt_.out();
        if(trailContext_){trailContext_->consumer=nullptr;trailContext_->finish=nullptr;trailContext_=nullptr;}
        trailPuffs_.clear();trailVertices_.clear();
        trailMotion_={};
        trailLift_=0;
        backgroundSurface_.out();
        background_.out();
        width_ = height_ = 0;
        camera_ = snapshot_ = used_ = false;
    }
    void beginFrame(bool enabled,bool detailedRefinement=false,const float *waterPlayer=nullptr,
                    uint64_t worldKey=0,ULONGLONG now=GetTickCount64()) {
        attemptedFan_=false;
        coverage_.beginFrame(enabled);
        wakeMotion_.frame(enabled?waterPlayer:nullptr,enabled?worldKey:0,now);
        const bool recordMotion=enabled&&detailedRefinement;
        native_refinement::request(this,recordMotion);
        if(rememberTrailMotion_&&!recordMotion)trailMotion_={};
        rememberTrailMotion_=recordMotion;
        if (!enabled || !used_) {
            backgroundSurface_.out();
            background_.out();
            width_ = height_ = 0;
        }
        camera_ = snapshot_ = used_ = false;
        draws_ = 0;
    }
    size_t bytes() const {
        return coverage_.bytes() + (background_.p ? size_t(width_) * height_ * 4 : 0);
    }
    ParticleMasks coverage() { return coverage_.resolve(); }
    void observe() {
        if (camera_)
            return;
        DWORD write = 0;
        device_->GetRenderState(D3DRS_ZWRITEENABLE, &write);
        if (!write)
            return;
        D3DMATRIX v{}, p{};
        D3DVIEWPORT9 vp{};
        if (FAILED(device_->GetTransform(D3DTS_VIEW, &v)) ||
            FAILED(device_->GetTransform(D3DTS_PROJECTION, &p)) || FAILED(device_->GetViewport(&vp)) ||
            std::abs(p._34 - 1) > .001f || std::abs(p._44) > .001f || p._11 <= 0 || p._22 <= 0)
            return;
        view_ = v;
        projection_ = p;
        viewport_ = vp;
        camera_ = true;
    }
    bool snapshotWorld(bool refresh = false) {
        if (refresh)
            snapshot_ = false;
        if (snapshot_)
            return true;
        Com<IDirect3DSurface9> target;
        D3DSURFACE_DESC desc{};
        if (FAILED(device_->GetRenderTarget(0, target.out())) || FAILED(target->GetDesc(&desc)))
            return false;
        if (background_.p && (width_ != desc.Width || height_ != desc.Height)) {
            backgroundSurface_.out();
            background_.out();
        }
        if (!background_.p &&
            (FAILED(device_->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format,
                                           D3DPOOL_DEFAULT, background_.out(), nullptr)) ||
             FAILED(background_->GetSurfaceLevel(0, backgroundSurface_.out())))) {
            backgroundSurface_.out();
            background_.out();
            return false;
        }
        width_ = desc.Width;
        height_ = desc.Height;
        snapshot_ =
            SUCCEEDED(device_->StretchRect(target, nullptr, backgroundSurface_, nullptr, D3DTEXF_NONE));
        used_ |= snapshot_;
        return snapshot_;
    }
    bool begin(const Settings &s, bool waterVisible, bool canSnapshot = true,ParticleDraw draw={},
               CharacterLight *light=nullptr, bool allowFan=false,
               IDirect3DSurface9 *worldTarget=nullptr,const DrawCall *submit=nullptr,float daylight=0) {
        FENB_TRAIL_SCOPE(Start);
        const bool protect=worldTarget && submit && canSnapshot && s.enabled && s.postEnabled();
        if ((!protect && !s.sfx && !(s.waterActive() && s.wakeStrength() > 0 && waterVisible)) || !camera_ || active_ || captured_)
            return false;
        const performance::EffectReads::Input inputState(device_);
        DWORD fvf = 0, z = 0, write = 0, blend = 0, src = 0, dst = 0, lit = 0, test = 0, stage1 = 0,
              coord = 0, transform = 0;
        inputState.GetFVF(&fvf);
        if ((fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZ || ((fvf & D3DFVF_TEXCOUNT_MASK) != D3DFVF_TEX1))
            return false;
        inputState.GetRenderState(D3DRS_ZWRITEENABLE, &write);
        inputState.GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
        inputState.GetRenderState(D3DRS_LIGHTING, &lit);
        inputState.GetRenderState(D3DRS_ALPHATESTENABLE, &test);
        if(write||!blend||lit||test)return false;
        Com<IDirect3DBaseTexture9> base;
        if(FAILED(device_->GetTexture(0,base.out()))||!base.p||base->GetType()!=D3DRTYPE_TEXTURE)return false;
        auto *texture=static_cast<IDirect3DTexture9 *>(base.p);
        const unsigned tagged=classify(texture);
        const unsigned material=tagged & 0xffu;
        // Armor trails (7), elemental ribbons (9) and dedicated model art
        // can also emit shared particles. Keep the decision local to the model.
        const bool elemental=(tagged & SfxWeaponLayer) || material==9 || material==10;
        const bool dedicated=(tagged & (SfxWeaponLayer|SfxGradedModel)) || material==7 || material==9;
        auto *model=native_refinement::current;
        if (model && dedicated) model->worldGraded=true;
        const bool gradedModel=dedicated || (model && model->worldGraded);
        const bool hand=(tagged & SfxHandLayer) && draw.type==D3DPT_TRIANGLEFAN &&
                        draw.primitives==2 && !draw.indices && !draw.buffered.indexed;
        const bool adaptive=protect && !elemental && !gradedModel && !hand && !(tagged & SfxGradedLayer);
        unsigned kind=material == 9 ? 1 : material == 10 ? 8 : material;
        // Only confirmed weapon art gets daylight compensation. Shared sparks
        // keep ordinary grading even when they follow a dedicated layer.
        const bool sunlit=elemental && daylight>0 && worldTarget && canSnapshot &&
                          s.enabled && (s.sfx || protect);
        if(!adaptive && !sunlit && (!kind||(!s.sfx&&kind!=3)))return false;
        inputState.GetRenderState(D3DRS_ZENABLE, &z);
        inputState.GetRenderState(D3DRS_SRCBLEND, &src);
        inputState.GetRenderState(D3DRS_DESTBLEND, &dst);
        const bool elementBlend=sunlit && dst==D3DBLEND_ONE;
        const bool plainElement=elementBlend && (!s.sfx || !kind);
        if(plainElement)kind=1; // Preserve native sampling for unstyled marks.
        if ((!z&&kind!=5)||(src != D3DBLEND_SRCALPHA && src != D3DBLEND_ONE) ||
            (dst != D3DBLEND_ONE && !(dst == D3DBLEND_INVSRCALPHA && src == D3DBLEND_SRCALPHA)))
            return false;
        DWORD blendOp = 0, separate = 0;
        inputState.GetRenderState(D3DRS_BLENDOP, &blendOp);
        inputState.GetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, &separate);
        // The native watercircle is a flat, non-indexed, four-vertex XYZ/UV
        // fan. Its fade stage can vary. The shared archer art is not enough.
        const bool ringFan = kind == 3 && waterVisible && s.waterV2 && !s.iceWater && canSnapshot &&
                             fvf == 0x102 && draw.type == D3DPT_TRIANGLEFAN && draw.primitives == 2 &&
                             !draw.data && !draw.buffered.indexed && draw.buffered.first == 0 &&
                             src == D3DBLEND_SRCALPHA && dst == D3DBLEND_ONE;
        if (blendOp != D3DBLENDOP_ADD || (separate && !ringFan))
            return false;
        Com<IDirect3DPixelShader9> original;
        inputState.GetPixelShader(original.out());
        if (original.p)
            return false;
        Com<IDirect3DVertexShader9> originalVertex;
        inputState.GetVertexShader(originalVertex.out());
        if (originalVertex.p)
            return false;
        D3DMATRIX world{}, view{}, projection{}, uv{};
        D3DVIEWPORT9 vp{};
        inputState.GetTransform(D3DTS_WORLD, &world);
        inputState.GetTransform(D3DTS_VIEW, &view);
        inputState.GetTransform(D3DTS_PROJECTION, &projection);
        inputState.GetTransform(D3DTS_TEXTURE0, &uv);
        inputState.GetViewport(&vp);
        const bool waterFan = ringFan && std::abs(world._12) < .001f && std::abs(world._22) < .001f &&
                              std::abs(world._32) > .01f && std::abs(world._31) < .001f &&
                              std::abs(world._33) < .001f;
        if (separate && !waterFan) return false;
        if (vp.X != viewport_.X || vp.Y != viewport_.Y || vp.Width != viewport_.Width ||
            vp.Height != viewport_.Height)
            return false;
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) {
                // A different depth range for effects does not change screen alignment.
                if (!(waterFan && c == 2 && r >= 2) &&
                    std::abs(projection.m[r][c] - projection_.m[r][c]) > .00001f)
                    return false;
                if (r < 3 && c < 3 && std::abs(view.m[r][c] - view_.m[r][c]) > .00001f)
                    return false;
            }
        inputState.GetTextureStageState(1, D3DTSS_COLOROP, &stage1);
        inputState.GetTextureStageState(0, D3DTSS_TEXCOORDINDEX, &coord);
        inputState.GetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, &transform);
        if (!waterFan && (stage1 != D3DTOP_DISABLE || coord ||
            (transform != D3DTTFF_DISABLE && transform != D3DTTFF_COUNT2)))
            return false;
        DWORD operations[6]{}, factor = 0, constant = 0;
        const D3DTEXTURESTAGESTATETYPE keys[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2,
                                                 D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
        for (int i = 0; i < 6; ++i)
            inputState.GetTextureStageState(0, keys[i], operations + i);
        if (!waterFan && (operations[0] < D3DTOP_SELECTARG1 || operations[0] > D3DTOP_ADD || operations[3] > D3DTOP_ADD))
            return false;
        for (int i : {1, 2, 4, 5})
            if (!waterFan && (((operations[i] & 15) > 3 && (operations[i] & 15) != 6) || operations[i] > 63))
                return false;
        inputState.GetRenderState(D3DRS_TEXTUREFACTOR, &factor);
        inputState.GetTextureStageState(0, D3DTSS_CONSTANT, &constant);
        float scale = std::sqrt(world._11 * world._11 + world._12 * world._12 + world._13 * world._13);
        bool wake = waterFan || (kind == 3 && waterVisible && fvf == 0x102 && std::abs(world._22) < .001f &&
                    std::abs(world._32) > .01f && src == D3DBLEND_SRCALPHA && dst == D3DBLEND_ONE &&
                    operations[0] == D3DTOP_SELECTARG1 && operations[1] == D3DTA_TEXTURE &&
                    operations[3] == D3DTOP_MODULATE && operations[4] == D3DTA_DIFFUSE &&
                    operations[5] == D3DTA_DIFFUSE);
        if (kind == 3 && !wake)
            kind = 1;
        // A new skill can have uncatalogued art. Only accept the native
        // depth-tested additive world pipeline, never generic alpha geometry.
        const bool particle=adaptive && !wake && z &&
                            (kind==1 || kind==2 || (!kind && dst==D3DBLEND_ONE));
        if (!kind || (!wake && !s.sfx && !particle && !plainElement)) {
            if (particle && coverage_.available(worldTarget))
                coverage_.replay(worldTarget,*submit);
            return false;
        }
        const bool softWake = wake && s.waterV2 && !s.iceWater;
        if (wake && (s.wakeStrength() <= 0 || (!snapshot_ && !canSnapshot) || (!snapshotWorld() && !softWake)))
            return false;
        const bool aura = kind == 6 || kind == 7 || kind == 8;
        const bool refinement = kind == 7 && s.sfxSmoothAura && s.sfxAura > 0 &&
                                (!transform || std::abs(uv._12) + std::abs(uv._21) < .00001f);
        auto &vertexShader=softWake ? wakeVS_ : vs_;
        if (!vertexShader.p && FAILED(device_->CreateVertexShader(softWake ? ShaderWakeVS : ShaderSfxVS, vertexShader.out())))
            return false;
        auto worldView = multiply(world, view), clip = multiply(worldView, projection);
        DWORD range = 0;
        inputState.GetRenderState(D3DRS_RANGEFOGENABLE, &range);
        float layout[] = {fvf & D3DFVF_DIFFUSE ? 1.f : 0.f, transform ? 1.f : 0.f, range ? 1.f : 0.f, 0};
        float c[11][4]{};
        const bool nativeParticle=particle && !s.sfx;
        const bool unstyled=nativeParticle || plainElement;
        c[0][0] = unstyled ? 1.f : s.sfxIntensity;
        c[0][1] = unstyled ? 0.f : s.sfxGlow;
        c[0][2] = unstyled ? 1.f : s.sfxSaturation;
        c[0][3] = unstyled ? 0.f : s.sfxSoftness;
        c[1][0] = float(operations[0]);
        c[1][1] = float(operations[1]);
        c[1][2] = float(operations[2]);
        c[1][3] = float(operations[3]);
        c[2][0] = float(operations[4]);
        c[2][1] = float(operations[5]);
        c[2][2] = src == D3DBLEND_SRCALPHA ? 1.f : 0.f;
        c[2][3] = s.sceneQuality ? 1.f : 0.f;
        unpack(factor, c[3]);
        unpack(constant, c[4]);
        c[5][2] = c[5][3] = 1;
        if (transform) {
            if (std::abs(uv._12) + std::abs(uv._21) < .00001f) {
                c[5][0] = std::min(uv._31, uv._31 + uv._11);
                c[5][1] = std::min(uv._32, uv._32 + uv._22);
                c[5][2] = std::max(uv._31, uv._31 + uv._11);
                c[5][3] = std::max(uv._32, uv._32 + uv._22);
            } else
                c[0][1] = c[0][3] = 0;
        }
        D3DSURFACE_DESC desc{};
        texture->GetLevelDesc(0, &desc);
        c[6][0] = 1.f / desc.Width;
        c[6][1] = 1.f / desc.Height;
        c[6][2] = float(kind);
        c[6][3] = aura ? 1.f : wake ? 1.f / (1 + scale * .45f) :
                                               1.f / (1 + std::max(0.f, float(draws_) - 64) * .015f);
        c[7][0] = width_ ? 1.f / width_ : 0;
        c[7][1] = height_ ? 1.f / height_ : 0;
        c[7][2] = snapshot_ ? 1.f : 0;
        c[7][3] = kind == 5 ? float(GetTickCount64() % 3600000) * .001f : s.wakeStrength();
        if (kind == 7)
            c[7][3] = float(GetTickCount64() % 120000) * (6.28318530718f / 120000);
        DWORD fog = 0, mode = 0, packed = 0, start = 0, end = 0, density = 0;
        inputState.GetRenderState(D3DRS_FOGENABLE, &fog);
        inputState.GetRenderState(D3DRS_FOGTABLEMODE, &mode);
        if (!mode)
            inputState.GetRenderState(D3DRS_FOGVERTEXMODE, &mode);
        inputState.GetRenderState(D3DRS_FOGCOLOR, &packed);
        inputState.GetRenderState(D3DRS_FOGSTART, &start);
        inputState.GetRenderState(D3DRS_FOGEND, &end);
        inputState.GetRenderState(D3DRS_FOGDENSITY, &density);
        unpack(packed, c[8]);
        c[9][0] = fog && mode ? 1.f : 0.f;
        c[9][1] = float(mode);
        memcpy(&c[9][2], &start, 4);
        memcpy(&c[9][3], &end, 4);
        memcpy(c[10], &density, 4);
        c[10][1] = aura ? s.sfxAura : 0;
        c[10][3] = refinement || elementBlend ? daylight : 0;
        if((material==7&&s.sfxAuraCustomColor)||(material==8&&s.sfxWeaponCustomColor)){
            c[10][2]=1;
            c[7][0]=kind==8?s.sfxWeaponR:s.sfxAuraR;
            c[7][1]=kind==8?s.sfxWeaponG:s.sfxAuraG;
            c[7][2]=kind==8?s.sfxWeaponB:s.sfxAuraB;
        }
        if (light && s.localLighting && s.characterLights && s.sfx && s.sfxAura>0 &&
            material>=7 && material<=10)
            sampleGlow(*light,draw,fvf,worldView,texture,c,s,material);
        const bool fullTexture=std::abs(c[5][0])+std::abs(c[5][1])+std::abs(c[5][2]-1)+std::abs(c[5][3]-1)<.00001f;
        if(refinement&&fullTexture&&captureTrail(draw,fvf,world,texture,c,src,dst)){
            trailShadows_=worldTarget && canSnapshot && s.shadowsActive() && s.shadowStrength>0;
            captured_=true;
#if defined(FENB_ENGINE_OPTIMIZATIONS) && !defined(FENB_DIAGNOSTICS)
            ++performance::trailStats.captured;
            // Live clients group refinement particles by model. A D3D-only
            // replay lacks that scope. Keep the same per-particle tint, light
            // and world position, and still emit one connected trail per model.
            if(allowFan && performance::engineEnabled() && fvf==0x102 && !draw.data &&
               !draw.buffered.indexed && !draw.buffered.first &&
               draw.type==D3DPT_TRIANGLEFAN && draw.primitives==2) {
                DWORD tag=0, size=sizeof(tag);
                if(!light || (SUCCEEDED(texture->GetPrivateData(EmitterTag,&tag,&size)) &&
                              size==sizeof(tag) && !(tag&1))) {
                    fan_.view=view;
                    memcpy(fan_.c,c,sizeof(c));
                    fan_.material=material;
                    fan_.texture=texture;
                    fan_.lights=light && s.localLighting && s.characterLights && s.sfx && s.sfxAura>0;
                }
            }
#endif
            ++draws_;
            return true;
        }
        auto &shader=softWake ? wakePS_ : refinement ? refinementPS_ : aura ? auraPS_ :
                     elementBlend ? elementPS_ : ps_;
        const DWORD *code=softWake ? ShaderWakePS : refinement ? ShaderRefinementPS : aura ? ShaderAuraPS :
                          elementBlend ? ShaderElementPS : ShaderSfxPS;
        if (!nativeParticle && !shader.p && FAILED(device_->CreatePixelShader(code,shader.out()))) return false;
        if (!saveState(wake)) return false;
        if (softWake) {
            wakeContact_=wakeMotion_.sample(world,scale);
            clip=multiply(multiply(wakeContact_.transform(),view),projection);
            c[0][0]=wakeContact_.age;
            c[0][1]=wakeContact_.impact ? 1.f : wakeContact_.moving ? 0.f : .55f;
            c[0][2]=wakeContact_.phase;
            c[0][3]=0;
            spray_=canSnapshot;
        }
        performance::EffectReads::invalidate();
        const bool capture=particle && coverage_.available(worldTarget);
        const bool parallel=capture && (coveragePS_.p ||
            SUCCEEDED(device_->CreatePixelShader(ShaderSfxCoveragePS,coveragePS_.out()))) && coverage_.bind();
        if (nativeParticle && !parallel) {
            // No bindings have changed. Leave the fixed-function draw intact.
            active_=false;
            if (capture) coverage_.replay(worldTarget,*submit);
            return false;
        }
        if (capture) {
            // Post now restores the original highlights. Ease positive boosts
            // near unity to avoid applying the old compensation twice.
            for (int i : {0,2}) {
                const float extra=std::max(0.f,c[0][i]-1.f);
                c[0][i]-=extra*std::max(0.f,1.f-extra);
            }
        }
        device_->SetVertexShader(vertexShader);
        device_->SetPixelShader(parallel ? coveragePS_.p : shader.p);
#ifdef FENB_ENGINE_OPTIMIZATIONS
        compactState_=!wake && performance::engineEnabled();
#endif
        if(compactState_){
            float rows[13][4];
            memcpy(rows,&clip,sizeof(clip));
            memcpy(rows+4,&uv,sizeof(uv));
            memcpy(rows+8,&worldView,sizeof(worldView));
            memcpy(rows+12,layout,sizeof(rows[12]));
            device_->SetVertexShaderConstantF(0,rows[0],13);
        } else {
            device_->SetVertexShaderConstantF(0, &clip.m[0][0], 4);
            device_->SetVertexShaderConstantF(4, &uv.m[0][0], 4);
            device_->SetVertexShaderConstantF(8, &worldView.m[0][0], 4);
            device_->SetVertexShaderConstantF(12, layout, 1);
        }
        device_->SetPixelShaderConstantF(0, c[0], 11);
        if(!compactState_ || savedFog_)device_->SetRenderState(D3DRS_FOGENABLE, FALSE);
        if (elementBlend) {
            elementSource_=src;
            if (src!=D3DBLEND_ONE) device_->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_ONE);
            device_->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
        }
        if (!unstyled)
            for(int i=0;i<2;++i)if(!compactState_ || savedFilters_[i]!=D3DTEXF_LINEAR)
                device_->SetSamplerState(0,filters_[i],D3DTEXF_LINEAR);
        if (capture && !parallel) coverage_.replay(worldTarget,*submit);
        if (wake) {
            device_->SetTexture(1, background_);
            device_->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            for (auto key : {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER})
                device_->SetSamplerState(1, key, D3DTEXF_LINEAR);
            device_->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            device_->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        }
#if defined(FENB_ENGINE_OPTIMIZATIONS) && !defined(FENB_DIAGNOSTICS)
        // A replay needs begin() for every fan. Only MRT follows a whole run.
        if (allowFan && (!capture || parallel) && compactState_ && fvf==0x102 && !draw.data && !draw.buffered.indexed &&
            !draw.buffered.first && draw.type==D3DPT_TRIANGLEFAN && draw.primitives==2 &&
            material!=3 && kind!=5 &&
            (!native_refinement::current || material==1 || material==2)) {
            bindFan();
            DWORD tag=0, size=sizeof(tag);
            if (!light || (SUCCEEDED(texture->GetPrivateData(EmitterTag,&tag,&size)) && size==sizeof(tag) && !(tag&1))) {
                fan_.view=view;
                fan_.projection=projection;
                fan_.dedicated=dedicated;
                fan_.gradedModel=gradedModel;
                if (refinement && savedFan_.p && operations[0]==D3DTOP_SELECTARG1 &&
                    operations[1]==D3DTA_TEXTURE && operations[3]==D3DTOP_MODULATE &&
                    operations[4]==D3DTA_TEXTURE && operations[5]==D3DTA_TFACTOR)
                    sprites_.begin(gpuData_,range!=0);
                memcpy(fan_.c,c,sizeof(c));
                fan_.material=material;
                fan_.texture=texture;
                fan_.lights=light && s.localLighting && s.characterLights && s.sfxAura>0 &&
                            material>=7 && material<=10;
            }
        }
#endif
        ++draws_;
        return true;
    }
    bool sameTexture(IDirect3DBaseTexture9 *p) const {
        return keepFan() && fan_.texture==p;
    }
    bool sameStream(IDirect3DVertexBuffer9 *p) const {
        if (!p || !keepFan()) return false;
        if (savedFan_.p) return p==savedFan_.p;
        Com<IDirect3DVertexBuffer9> stream;
        UINT offset=0, step=0;
        return SUCCEEDED(device_->GetStreamSource(0,stream.out(),&offset,&step)) &&
               !offset && step==20 && p==stream.p;
    }
    void enableTrailBatch(){
#ifdef FENB_FRAME_LAB
        if(!trail_timing::stats.useBatch())return;
#endif
        batchTrail_=captured_ && keepFan() && trailCorners_.valid && fan_.material==7;
    }
    bool batchingTrail() const{return batchTrail_;}
    bool keepFan() const { return (active_ || captured_) && fan_.texture; }
    bool nextFan(const Settings &s, CharacterLight &light, HRESULT &result,
                 const D3DMATRIX *matrix=nullptr, const DWORD *tint=nullptr) {
        FENB_TRAIL_SCOPE(Reuse);
        if (!keepFan()) return false;
        if (captured_) {
            auto *context=native_refinement::current;
            if(!context || trailArt_.p!=fan_.texture || trailPuffs_.size()>=256)return false;
            if(betweenTrails_){
                if(!context->model || context->consumer || context->finish || trailContext_)return false;
            }else if(trailContext_!=context)return false;
        } else {
            auto *model=native_refinement::current;
            if (model && fan_.material!=1 && fan_.material!=2) return false;
            // A new model must classify its own first weapon layer even
            // when the previous model left the same texture bound.
            if (fan_.dedicated) {
                if (model) model->worldGraded=true;
            } else if (fan_.gradedModel != (model && model->worldGraded)) return false;
        }
        D3DMATRIX world{};
        DWORD factor=0;
        if (matrix) world=*matrix;
        else if (FAILED(device_->GetTransform(D3DTS_WORLD,&world))) return false;
        if (tint) factor=*tint;
        else if (FAILED(device_->GetRenderState(D3DRS_TEXTUREFACTOR,&factor))) return false;
        auto &c=fan_.c;
        unpack(factor,c[3]);
        if(captured_) {
            FENB_TRAIL_SCOPE(ReuseTrail);
            ParticleDraw draw{D3DPT_TRIANGLEFAN,2,nullptr,0,nullptr,D3DFMT_UNKNOWN,0,0,{D3DPT_TRIANGLEFAN,0,2}};
            if(!trailCorners_.append(world,c[3][3],trailPuffs_)){
                if(betweenTrails_ || !captureTrail(draw,0x102,world,fan_.texture,c,trailSource_,D3DBLEND_ONE))
                    return false;
            }
            if(betweenTrails_){
                // Fresh trajectory per model. The shader uses the original
                // style, fog and projection, with tint in the vertices.
                auto *context=native_refinement::current;
                trailContext_=context;
                context->consumer=this;
                context->finish=[](void *owner){static_cast<SfxFX *>(owner)->finishTrail(true);};
                betweenTrails_=false;
            }
            if(fan_.lights)
                sampleGlow(light,draw,0x102,multiply(world,fan_.view),fan_.texture,c,s,fan_.material);
            ++draws_;
            ++performance::trailStats.captured;
            ++performance::trailStats.reused;
            result=D3D_OK;
            return true;
        }
        auto worldView=multiply(world,fan_.view), clip=multiply(worldView,fan_.projection);
        if(c[6][2]<6) c[6][3]=1.f/(1+std::max(0.f,float(draws_)-64)*.015f);
        if(c[6][2]==7) c[7][3]=float(GetTickCount64()%120000)*(6.28318530718f/120000);
        const bool queued=sprites_.append(clip,worldView,c[3][3],c[7][3]);
        if (!queued && (FAILED(device_->SetVertexShaderConstantF(0,clip.m[0],4)) ||
            FAILED(device_->SetVertexShaderConstantF(8,worldView.m[0],4)) ||
            FAILED(device_->SetPixelShaderConstantF(3,c[3],5)))) return false;
        if (fan_.lights) {
            ParticleDraw draw{D3DPT_TRIANGLEFAN,2,nullptr,0,nullptr,D3DFMT_UNKNOWN,0,0,{D3DPT_TRIANGLEFAN,0,2}};
            sampleGlow(light,draw,0x102,worldView,fan_.texture,c,s,fan_.material);
        }
        ++draws_;
        if(savedFan_.p) ++performance::fanStats.mirrored;
        if (queued)
            result=sprites_.full()?sprites_.flush(device_,gpuFan_,vs_,refinementPS_,c,false):D3D_OK;
        else result=device_->DrawPrimitive(D3DPT_TRIANGLEFAN,0,2);
        return true;
    }
    bool skipNativeDraw()const{return captured_;}
    void grassClearance(float height) {
        // Detached vapor can rise above the blades while its head stays
        // attached to the armor and the real scene depth still applies.
        if(captured_)trailLift_=std::min(.4f,height*.48f);
    }
    void end(bool up = false, bool indexed = false) {
        coverage_.unbind();
        if(batchTrail_){
            flushTrails();
            if(betweenTrails_){trailArt_.out();trailLift_=0;}
            batchTrail_=betweenTrails_=false;
        }
        if(savedFan_.p) {
            sprites_.flush(device_,gpuFan_,vs_,refinementPS_,fan_.c,true);
            if(FAILED(device_->SetStreamSource(0,savedFan_,0,20))) skipFan_=true;
            savedFan_.out();
        }
        fan_.texture=nullptr;
        if(captured_){
            // Skipped UP calls must retain the D3D9 stream/index-clearing contract.
            if(up){device_->SetStreamSource(0,nullptr,0,0);if(indexed)device_->SetIndices(nullptr);}
            captured_=false;return;
        }
        if (!active_)
            return;
        if (spray_) {
            water_wake::spray(device_,wakeContact_,view_,projection_,up);
            spray_=false;
        }
        device_->SetVertexShader(nullptr);
        device_->SetPixelShader(nullptr);
        device_->SetVertexShaderConstantF(0, savedVertex_[0], 13);
        device_->SetPixelShaderConstantF(0, savedPixel_[0], 11);
        if(!compactState_ || savedFog_)device_->SetRenderState(D3DRS_FOGENABLE, savedFog_);
        for(int i=0;i<2;++i)if(!compactState_ || savedFilters_[i]!=D3DTEXF_LINEAR)
            device_->SetSamplerState(0,filters_[i],savedFilters_[i]);
        if (elementSource_) {
            if (elementSource_!=D3DBLEND_ONE) device_->SetRenderState(D3DRS_SRCBLEND,elementSource_);
            device_->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_ONE);
            elementSource_=0;
        }
        if (wakeState_) {
            device_->SetTexture(1, savedTexture_);
            savedTexture_.out();
            device_->SetRenderState(D3DRS_DESTBLEND, savedDestination_);
            for (int i = 0; i < 4; ++i)
                device_->SetSamplerState(1, wakeSampler_[i], savedWakeSampler_[i]);
        }
        // Draw*UP already performs the native stream/index clearing. No unrelated state is rebound.
        active_ = wakeState_ = false;
    }
};
#undef FENB_TRAIL_SCOPE
