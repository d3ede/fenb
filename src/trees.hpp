#pragma once
#include "performance/effect_reads.hpp"
#include "settings.hpp"
#include "scene_tags.hpp"
#include "draw_call.hpp"
#include "generated/trees.hpp"
#include <bcrypt.h>
#include <cstring>
#include <array>
#include <bit>
#include <cstdint>

// Replaces exactly identified native tree materials.
class TreeFX {
    IDirect3DDevice9 *device_;
    std::array<Com<IDirect3DTexture9>,std::size(TreeTextures)> textures_;
    std::array<std::unique_ptr<unsigned char[]>,std::size(TreeTextures)> pending_;
    std::array<bool,std::size(TreeTextures)> failed_{};
    Com<IDirect3DBaseTexture9> saved_;
    BCRYPT_ALG_HANDLE hash_=nullptr;
    bool active_=false,enabled_=false,foliage_=false;
    static constexpr DWORD NoStage=~DWORD(0);
    DWORD fadeStage_=NoStage,fadeOp_=0,fadeValue_=0;
    D3DTEXTURESTAGESTATETYPE fadeArg_=D3DTSS_ALPHAARG2;
    bool fadeDepth_=false;
    void endFade() {
        if (fadeDepth_) {
            device_->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
            fadeDepth_=false;
        }
        if (fadeStage_!=NoStage) {
            device_->SetTextureStageState(fadeStage_,D3DTSS_ALPHAOP,fadeOp_);
            device_->SetTextureStageState(fadeStage_,fadeArg_,fadeValue_);
            fadeStage_=NoStage;
        }
    }
    unsigned identify(IDirect3DTexture9 *texture) {
        unsigned id=0;DWORD size=sizeof(id);
        if(SUCCEEDED(texture->GetPrivateData(TreeTag,&id,&size))&&size==sizeof(id))
            return id<=std::size(TreeAssets)?id:0;
        D3DSURFACE_DESC desc{};
        if(FAILED(texture->GetLevelDesc(0,&desc))||desc.Pool!=D3DPOOL_MANAGED||desc.Usage)return 0;
        bool candidate=false;
        for(const auto&a:TreeAssets)candidate|=a.width==desc.Width&&a.height==desc.Height;
        UINT rows=desc.Height,bytes=0;
        if(desc.Format==D3DFMT_A8R8G8B8||desc.Format==D3DFMT_X8R8G8B8)bytes=desc.Width*4;
        else if(desc.Format==D3DFMT_A1R5G5B5||desc.Format==D3DFMT_A4R4G4B4||desc.Format==D3DFMT_R5G6B5)bytes=desc.Width*2;
        else if(desc.Format==D3DFMT_DXT1||desc.Format==D3DFMT_DXT3||desc.Format==D3DFMT_DXT5){
            rows=(desc.Height+3)/4;bytes=(desc.Width+3)/4*(desc.Format==D3DFMT_DXT1?8:16);
        }
        if(candidate&&bytes) {
            if(!hash_&&BCryptOpenAlgorithmProvider(&hash_,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return 0;
            D3DLOCKED_RECT lock{};
            if(FAILED(texture->LockRect(0,&lock,nullptr,D3DLOCK_READONLY)))return 0;
            BCRYPT_HASH_HANDLE hash=nullptr;unsigned char digest[32]{};
            bool ok=BCryptCreateHash(hash_,&hash,nullptr,0,nullptr,0,0)>=0;
            for(UINT row=0;ok&&row<rows;row++)ok=BCryptHashData(hash,(PUCHAR)lock.pBits+row*lock.Pitch,bytes,0)>=0;
            ok=ok&&BCryptFinishHash(hash,digest,sizeof(digest),0)>=0;
            if(hash)BCryptDestroyHash(hash);texture->UnlockRect(0);
            if(!ok)return 0;
            size_t lo=0,hi=std::size(TreeIdentities);
            while(lo<hi){const size_t mid=(lo+hi)/2;if(memcmp(TreeIdentities[mid].hash,digest,32)<0)lo=mid+1;else hi=mid;}
            if(lo<std::size(TreeIdentities)&&!memcmp(TreeIdentities[lo].hash,digest,32))id=TreeIdentities[lo].asset+1;
        }
        texture->SetPrivateData(TreeTag,&id,sizeof(id),0);return id;
    }
    IDirect3DTexture9 *replacement(unsigned asset) {
        const auto &a=TreeAssets[asset];
        const unsigned index=a.slot;
        if(textures_[index].p||failed_[index])return textures_[index];
        auto pixels=std::move(pending_[index]);
        if(!pixels)pixels=TreeTextures[index].unpack();
        if(!pixels){failed_[index]=true;return nullptr;}
        Com<IDirect3DTexture9> texture;
        if(FAILED(device_->CreateTexture(a.width,a.height,a.levels,0,D3DFORMAT(a.format),D3DPOOL_MANAGED,texture.out(),nullptr))){failed_[index]=true;return nullptr;}
        unsigned width=a.width,height=a.height,offset=0;
        for(unsigned level=0;level<a.levels;level++){
            const unsigned rows=std::max(1u,(height+3)/4),bytes=std::max(1u,(width+3)/4)*(a.format==D3DFMT_DXT1?8:16);
            D3DLOCKED_RECT lock{};
            if(FAILED(texture->LockRect(level,&lock,nullptr,0))){failed_[index]=true;return nullptr;}
            for(unsigned row=0;row<rows;row++)memcpy((BYTE*)lock.pBits+row*lock.Pitch,pixels.get()+offset+row*bytes,bytes);
            if(FAILED(texture->UnlockRect(level))){failed_[index]=true;return nullptr;}
            offset+=rows*bytes;width=std::max(1u,width/2);height=std::max(1u,height/2);
        }
        textures_[index].p=texture.p;texture.p=nullptr;return textures_[index];
    }
    unsigned placementAsset(unsigned index) const {
        const unsigned alternate = TreeAssets[index].alternate;
        if (alternate == index) return index;
        D3DMATRIX world{};
        if (FAILED(device_->GetTransform(D3DTS_WORLD, &world))) return index;
        // Hash the static object's translation, independent of view and draw order.
        uint32_t hash = 0;
        for (float coordinate : {world._41, world._42, world._43}) {
            if (!std::isfinite(coordinate)) return index;
            hash = (hash ^ (coordinate == 0.f ? 0u : std::bit_cast<uint32_t>(coordinate))) * 0x9e3779b1u;
        }
        hash ^= hash >> 16;
        hash *= 0x7feb352du;
        hash ^= hash >> 15;
        return hash & 1 ? alternate : index;
    }
    IDirect3DTexture9 *styleTexture(unsigned index, const SurfaceDraw &draw) {
        // Shared native atlases can have different replacements by model and LOD.
        auto style = std::lower_bound(std::begin(TreeStyles), std::end(TreeStyles), index,
            [](const TreeStyle &entry, unsigned source) { return entry.source < source; });
        const auto first=style;
        for (; style != std::end(TreeStyles) && style->source == index; ++style)
            if (draw.indexed && draw.type==D3DPT_TRIANGLELIST && !draw.baseVertex && !draw.minVertex &&
                style->vertices == draw.vertices && style->firstIndex == draw.first &&
                style->triangles == draw.primitives)
                return replacement(style->replacement);
        // Other regions reuse the same atlas on different meshes and LODs.
        return first!=std::end(TreeStyles)&&first->source==index?replacement(first->replacement):nullptr;
    }
  public:
    explicit TreeFX(IDirect3DDevice9 *device):device_(device){}
    ~TreeFX(){invalidate();if(hash_)BCryptCloseAlgorithmProvider(hash_,0);}
    // At device creation, move decoding out of the first frame. Upload lazily
    // and release each staging buffer immediately after its first use.
    void preload(const Settings &s) {
        if(!enabled(s,true))return;
        for(const auto &a:TreeAssets){
            if(a.kind==VegetationKind::Bark ? !s.treeBark : !(s.treeFoliage||s.treeWinterFoliage))continue;
            if(!pending_[a.slot]&&!textures_[a.slot].p)pending_[a.slot]=TreeTextures[a.slot].unpack();
        }
        enabled_=true;
    }
    // Camera occlusion fades are translucent world draws. They must test
    // against the scene, but a flat leaf card is not the visible receiver.
    void beginFade(DWORD fvf) {
        const performance::EffectReads::Input inputState(device_);
        if (fadeDepth_ || fadeStage_!=NoStage || (active_ && !foliage_) ||
            (fvf!=0x112 && fvf!=0x212 && fvf!=0x142 && fvf!=0x102)) return;
        DWORD blend=0,src=0,dst=0,z=0,write=0,test=0,func=0,ref=0,op=0;
        if (FAILED(inputState.GetRenderState(D3DRS_ALPHABLENDENABLE,&blend)) || !blend ||
            FAILED(inputState.GetRenderState(D3DRS_SRCBLEND,&src)) || src!=D3DBLEND_SRCALPHA ||
            FAILED(inputState.GetRenderState(D3DRS_DESTBLEND,&dst)) || dst!=D3DBLEND_INVSRCALPHA ||
            FAILED(inputState.GetRenderState(D3DRS_BLENDOP,&op)) || op!=D3DBLENDOP_ADD ||
            FAILED(inputState.GetRenderState(D3DRS_ZENABLE,&z)) || !z ||
            FAILED(inputState.GetRenderState(D3DRS_ZWRITEENABLE,&write)) ||
            FAILED(inputState.GetRenderState(D3DRS_ALPHATESTENABLE,&test))) return;
        // A nonzero cutoff normally means solid leaves. Only accept that
        // pass if the texture stages also apply an explicit translucent fade.
        if (test && (FAILED(inputState.GetRenderState(D3DRS_ALPHAFUNC,&func)) ||
                     FAILED(inputState.GetRenderState(D3DRS_ALPHAREF,&ref)) ||
                     (func!=D3DCMP_ALWAYS && func!=D3DCMP_GREATER && func!=D3DCMP_GREATEREQUAL))) return;
        const bool cutout=test && func!=D3DCMP_ALWAYS && ref;
        if (cutout) {
            DWORD factor=0;
            if (FAILED(inputState.GetRenderState(D3DRS_TEXTUREFACTOR,&factor)) || (factor>>24)==255) return;
        }
        if (!active_) {
            D3DMATRIX projection{};
            Com<IDirect3DBaseTexture9> base;
            Com<IDirect3DVertexShader9> vs;
            Com<IDirect3DPixelShader9> ps;
            if (FAILED(inputState.GetTransform(D3DTS_PROJECTION,&projection)) ||
                std::abs(projection._34)<.00001f || std::abs(projection._44)>.00001f ||
                FAILED(inputState.GetVertexShader(vs.out())) || vs.p ||
                FAILED(inputState.GetPixelShader(ps.out())) || ps.p ||
                FAILED(device_->GetTexture(0,base.out())) || !base.p || base->GetType()!=D3DRTYPE_TEXTURE) return;
            const unsigned id=identify(static_cast<IDirect3DTexture9 *>(base.p));
            if (!id || TreeAssets[id-1].kind!=VegetationKind::Foliage) return;
        }
        // A selected fade factor alone also blends the black RGB in the
        // transparent parts of DXT leaves. Multiply by coverage exactly once.
        // On stage 1 CURRENT already carries stage 0's texture alpha.
        bool fading=!cutout;
        for (DWORD stage=0;stage<2;++stage) {
            DWORD color=0,alpha=0,a=0,b=0;
            if (FAILED(inputState.GetTextureStageState(stage,D3DTSS_COLOROP,&color)) || color==D3DTOP_DISABLE ||
                FAILED(inputState.GetTextureStageState(stage,D3DTSS_ALPHAOP,&alpha)) ||
                FAILED(inputState.GetTextureStageState(stage,D3DTSS_ALPHAARG1,&a)) ||
                FAILED(inputState.GetTextureStageState(stage,D3DTSS_ALPHAARG2,&b))) break;
            if (alpha==D3DTOP_MODULATE && (a==D3DTA_TFACTOR || b==D3DTA_TFACTOR)) {
                fading=true;
                break;
            }
            if (alpha!=D3DTOP_SELECTARG1 && alpha!=D3DTOP_SELECTARG2) break;
            const DWORD selected=alpha==D3DTOP_SELECTARG1?a:b;
            if (!stage && selected==D3DTA_TEXTURE) continue;
            const bool diffuse=selected==D3DTA_DIFFUSE || (!stage && selected==D3DTA_CURRENT);
            if (selected!=D3DTA_TFACTOR && (cutout || !diffuse)) break;
            performance::EffectReads::invalidate();
            fadeStage_=stage;
            fadeOp_=alpha;
            fadeArg_=alpha==D3DTOP_SELECTARG1?D3DTSS_ALPHAARG2:D3DTSS_ALPHAARG1;
            fadeValue_=alpha==D3DTOP_SELECTARG1?b:a;
            if (FAILED(device_->SetTextureStageState(stage,fadeArg_,stage?D3DTA_CURRENT:D3DTA_TEXTURE)) ||
                FAILED(device_->SetTextureStageState(stage,D3DTSS_ALPHAOP,D3DTOP_MODULATE)))
                endFade();
            else fading=true;
            break;
        }
        if (write && fading) performance::EffectReads::invalidate();
        if (write && fading && SUCCEEDED(device_->SetRenderState(D3DRS_ZWRITEENABLE,FALSE))) fadeDepth_=true;
    }
    void end(){
        endFade();
        if(active_){device_->SetTexture(0,saved_);active_=false;saved_.out();}
    }
    void invalidate(){end();for(auto&t:textures_)t.out();pending_={};failed_.fill(false);enabled_=false;}
    void beginFrame(bool enabled){if(!enabled&&enabled_)invalidate();enabled_=enabled;}
    IDirect3DTexture9 *nativeFoliage() const {
        return active_ && foliage_ ? static_cast<IDirect3DTexture9 *>(saved_.p) : nullptr;
    }
    static bool inFlaris(uint64_t worldKey, float x, float z) {
        // Madrigal's Flaris continent boundary on the supported client.
        if (uint32_t(worldKey) != 1) return false;
        constexpr float boundary[][2] = {
            {6159,3407}, {6350,3825}, {6736,4649}, {7246,4570}, {8258,5022}, {8213,4367},
            {8021,4037}, {8017,3496}, {7245,2685}, {6783,2631}, {6366,2922}, {7087,8157},
            {6393,3207}, {6390,3200}
        };
        bool inside = false;
        for (size_t i=0,j=std::size(boundary)-1; i<std::size(boundary); j=i++) {
            const auto &a=boundary[i], &b=boundary[j];
            if ((a[1]>z)!=(b[1]>z) && x<(b[0]-a[0])*(z-a[1])/(b[1]-a[1])+a[0]) inside=!inside;
        }
        return inside;
    }
    static bool enabled(const Settings &s, bool flaris) {
        return s.enabled && s.trees && (s.treeBark || s.treeFoliage || (flaris && s.treeWinterFoliage));
    }
    bool begin(const Settings &s, bool flaris = false, const SurfaceDraw &draw = {}) {
        const performance::EffectReads::Input inputState(device_);
        if (active_ || !enabled(s, flaris)) return false;
        DWORD fvf=0,z=0;D3DMATRIX projection{};
        if(FAILED(inputState.GetFVF(&fvf))||(fvf!=0x112&&fvf!=0x212)||
           FAILED(inputState.GetRenderState(D3DRS_ZENABLE,&z))||!z||
           FAILED(inputState.GetTransform(D3DTS_PROJECTION,&projection))||
           std::abs(projection._34)<.00001f||std::abs(projection._44)>.00001f)return false;
        Com<IDirect3DVertexShader9> vs;Com<IDirect3DPixelShader9> ps;
        if(FAILED(inputState.GetVertexShader(vs.out()))||FAILED(inputState.GetPixelShader(ps.out()))||vs.p||ps.p)return false;
        Com<IDirect3DBaseTexture9> original;
        if(FAILED(device_->GetTexture(0,original.out()))||!original.p||original->GetType()!=D3DRTYPE_TEXTURE)return false;
        const unsigned id=identify(static_cast<IDirect3DTexture9*>(original.p));
        if(!id)return false;
        const unsigned index = id - 1;
        const auto &asset = TreeAssets[index];
        if (asset.flarisOnly && !flaris) return false;
        const bool foliage = asset.kind == VegetationKind::Foliage;
        const bool winter = foliage && flaris && s.treeWinterFoliage && asset.winter != index;
        if (foliage ? !winter && !s.treeFoliage : !s.treeBark) return false;
        auto *texture = !s.treeAlternativeStyle && !winter ? styleTexture(index, draw) : nullptr;
        if (!texture) {
            const unsigned placement = placementAsset(index);
            const unsigned selected = winter ? TreeAssets[placement].winter : placement;
            const unsigned fallback = winter ? asset.winter : index;
            texture = replacement(selected);
            if (!texture && selected != fallback) texture = replacement(fallback);
        }
        if (!texture || FAILED(device_->SetTexture(0,texture))) return false;
        saved_.p=original.p;original.p=nullptr;active_=enabled_=true;
        foliage_=foliage;
        return true;
    }
    size_t bytes()const{size_t bytes=0;for(size_t i=0;i<textures_.size();i++)if(textures_[i].p)bytes+=TreeTextures[i].size;return bytes;}
};
