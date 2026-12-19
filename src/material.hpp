#pragma once
#include "performance/effect_reads.hpp"
#include "settings.hpp"
#include "scene_tags.hpp"
#include "performance/engine_switch.hpp"
#include "generated/material_catalog.hpp"
#include <generated/material_ps.hpp>
#include <generated/material_bark_ps.hpp>
#include <generated/material_snow_ps.hpp>
#include <generated/material_winter_ps.hpp>
#include <bcrypt.h>
#include <cstring>

// Keep native vertex processing, depth, streams and declarations for every material.
class MaterialFX {
    IDirect3DDevice9 *device_;
    Com<IDirect3DPixelShader9> ps_;
    Com<IDirect3DPixelShader9> barkPs_;
    Com<IDirect3DPixelShader9> snowPs_;
    Com<IDirect3DPixelShader9> winterPs_;
    Com<IDirect3DTexture9> detail_;
    Com<IDirect3DBaseTexture9> savedDetail_;
    static constexpr D3DSAMPLERSTATETYPE DetailStates[] = {D3DSAMP_ADDRESSU,D3DSAMP_ADDRESSV,
        D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER,D3DSAMP_MIPFILTER,D3DSAMP_SRGBTEXTURE,
        D3DSAMP_MAXMIPLEVEL,D3DSAMP_MIPMAPLODBIAS};
    DWORD savedSampler_[std::size(DetailStates)]{};
    BCRYPT_ALG_HANDLE hash_ = nullptr;
    static constexpr UINT PixelConstants = 17;
    float savedPixel_[PixelConstants][4]{};
    struct Coordinates { DWORD index=0,transform=0,wrap=0; D3DMATRIX matrix{}; } savedCoordinates_[2];
    DWORD savedFog_ = 0;
    bool active_ = false;
    // Only undo overrides that were necessary for this exact material.
    unsigned detailMask_=0, coordinateMask_=0;
    bool changedTexture_=false, changedFog_=false;
    bool detailFailed_ = false;
    bool detailTexture() {
        if(detail_.p)return true;
        if(detailFailed_)return false;
        constexpr unsigned size=128;
        // Independent fine facets and low-amplitude albedo grain. Snow stays a
        // matte surface; correlated height noise must not make rounded foam.
        auto random=[](unsigned x,unsigned y,unsigned seed) {
            unsigned h=x*0x9e3779b9u+y*0x85ebca6bu+seed;
            h^=h>>16;h*=0x7feb352du;h^=h>>15;h*=0x846ca68bu;h^=h>>16;
            return float(h&65535)/65535;
        };
        std::vector<DWORD> pixels(size*size);
        auto byte=[](float v){return DWORD(std::clamp(v,0.f,1.f)*255+.5f);};
        for(unsigned y=0;y<size;++y)for(unsigned x=0;x<size;++x) {
            const float dx=random(x,y,31)*2-1,dy=random(x,y,89)*2-1;
            pixels[y*size+x]=(byte(random(x,y,127))<<24)|(byte(.5f+dx*.5f)<<16)|
                (byte(.5f+dy*.5f)<<8)|byte(random(x,y,193));
        }
        if(FAILED(device_->CreateTexture(size,size,0,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,detail_.out(),nullptr))){detailFailed_=true;return false;}
        unsigned width=size;
        for(UINT level=0;level<detail_->GetLevelCount();++level) {
            D3DLOCKED_RECT lock{};
            if(FAILED(detail_->LockRect(level,&lock,nullptr,0))){detail_.out();detailFailed_=true;return false;}
            for(unsigned y=0;y<width;++y)memcpy((BYTE *)lock.pBits+y*lock.Pitch,pixels.data()+y*width,width*4);
            detail_->UnlockRect(level);
            if(width==1)break;
            std::vector<DWORD> next(width*width/4);
            for(unsigned y=0;y<width/2;++y)for(unsigned x=0;x<width/2;++x) {
                DWORD v=0;
                for(unsigned shift:{0u,8u,16u,24u}) {
                    unsigned sum=0;
                    for(unsigned b=0;b<2;++b)for(unsigned a=0;a<2;++a)sum+=(pixels[(y*2+b)*width+x*2+a]>>shift)&255;
                    v|=((sum+2)/4)<<shift;
                }
                next[y*(width/2)+x]=v;
            }
            pixels=std::move(next);width/=2;
        }
        return true;
    }
    static void rgba(DWORD v,float *out) {
        for(int i=0;i<3;++i)out[i]=float((v>>(16-8*i))&255)/255;
        out[3]=float(v>>24)/255;
    }
    unsigned classify(IDirect3DTexture9 *texture) {
        DWORD kind=0,size=sizeof(kind);
        if(SUCCEEDED(texture->GetPrivateData(MaterialTag,&kind,&size))&&size==sizeof(kind))return kind;
        D3DSURFACE_DESC desc{};
        if(FAILED(texture->GetLevelDesc(0,&desc))||desc.Pool!=D3DPOOL_MANAGED||desc.Usage)return 0;
        UINT bytes=0,rows=desc.Height;
        if(desc.Format==D3DFMT_A8R8G8B8||desc.Format==D3DFMT_X8R8G8B8)bytes=desc.Width*4;
        else if(desc.Format==D3DFMT_A1R5G5B5||desc.Format==D3DFMT_A4R4G4B4||desc.Format==D3DFMT_R5G6B5)bytes=desc.Width*2;
        else if(desc.Format==D3DFMT_DXT1||desc.Format==D3DFMT_DXT3||desc.Format==D3DFMT_DXT5){
            rows=(desc.Height+3)/4;bytes=(desc.Width+3)/4*(desc.Format==D3DFMT_DXT1?8:16);
        } else return 0;
        if(!hash_)BCryptOpenAlgorithmProvider(&hash_,BCRYPT_SHA256_ALGORITHM,nullptr,0);
        D3DLOCKED_RECT lock{};
        if(!hash_||FAILED(texture->LockRect(0,&lock,nullptr,D3DLOCK_READONLY)))return 0;
        BCRYPT_HASH_HANDLE hash=nullptr;
        unsigned char digest[32]{};
        bool ok=BCryptCreateHash(hash_,&hash,nullptr,0,nullptr,0,0)>=0;
        for(UINT row=0;ok&&row<rows;++row)ok=BCryptHashData(hash,(PUCHAR)lock.pBits+row*lock.Pitch,bytes,0)>=0;
        ok=ok&&BCryptFinishHash(hash,digest,32,0)>=0;
        if(hash)BCryptDestroyHash(hash);
        texture->UnlockRect(0);
        if(!ok)return 0;
        size_t lo=0,hi=std::size(MaterialIdentities);
        while(lo<hi){size_t mid=(lo+hi)/2;if(memcmp(MaterialIdentities[mid].hash,digest,32)<0)lo=mid+1;else hi=mid;}
        if(lo<std::size(MaterialIdentities)&&!memcmp(MaterialIdentities[lo].hash,digest,32)){
            const auto &identity=MaterialIdentities[lo];
            kind=identity.kind|(unsigned(identity.winter)<<8)|(identity.bahara ? BaharaSand : 0);
        }
        texture->SetPrivateData(MaterialTag,&kind,sizeof(kind),0);
        return kind;
    }
public:
    bool baharaSand(IDirect3DTexture9 *texture) { return (classify(texture)&BaharaSand)!=0; }
    explicit MaterialFX(IDirect3DDevice9 *d):device_(d){}
    ~MaterialFX(){invalidate();if(hash_)BCryptCloseAlgorithmProvider(hash_,0);}
    void invalidate(){end();ps_.out();barkPs_.out();snowPs_.out();winterPs_.out();detail_.out();detailFailed_=false;}
    bool begin(const Settings &s, bool flaris = false, bool fast = false) {
        const bool relief = s.materials && s.materialStrength > 0;
        const bool winterEnabled = flaris && (s.winterGround || s.winterProps);
        if(active_||!s.enabled||(!relief&&!winterEnabled))return false;
        const performance::EffectReads::Input inputState(device_);
        DWORD fvf=0,z=0,write=0,test=0,blend=0,src=0,dst=0,specular=0;
        if(FAILED(inputState.GetFVF(&fvf))||(fvf!=0x112&&fvf!=0x212))return false;
        Com<IDirect3DBaseTexture9> base;
        if(FAILED(device_->GetTexture(0,base.out()))||!base.p||base->GetType()!=D3DRTYPE_TEXTURE)return false;
        auto *texture=static_cast<IDirect3DTexture9 *>(base.p);
        const unsigned material=classify(texture);
        const unsigned kind=std::min(material&255,7u);
        const auto winter=WinterSurface((material>>8)&255);
        const bool floor=winter==WinterSurface::Ground||winter==WinterSurface::Paving;
        const bool snow=winterEnabled&&winter>WinterSurface::None&&winter<=WinterSurface::Hedge&&
                        (floor?s.winterGround:s.winterProps);
        if(!snow&&(!relief||!kind))return false;
        // The extra relief is sub-pixel far down the street. Preserve terrain,
        // seasonal recolouring and vertices already in world coordinates.
        float detailWeight=1.f;
        if(fast && !snow && fvf==0x112) {
            D3DMATRIX model{}, camera{};
            if(SUCCEEDED(inputState.GetTransform(D3DTS_WORLD,&model)) &&
               (model._41 || model._42 || model._43) &&
               SUCCEEDED(inputState.GetTransform(D3DTS_VIEW,&camera))) {
                const float z=model._41*camera._13+model._42*camera._23+model._43*camera._33+camera._43;
                if(z>=26.f) return false;
                if(z>12.f) detailWeight=(26.f-z)/14.f;
            }
        }
        Com<IDirect3DVertexShader9> vs;Com<IDirect3DPixelShader9> ps;
        inputState.GetVertexShader(vs.out());inputState.GetPixelShader(ps.out());
        if(vs.p||ps.p)return false;
        inputState.GetRenderState(D3DRS_ZENABLE,&z);inputState.GetRenderState(D3DRS_ZWRITEENABLE,&write);
        inputState.GetRenderState(D3DRS_ALPHATESTENABLE,&test);inputState.GetRenderState(D3DRS_ALPHABLENDENABLE,&blend);
        inputState.GetRenderState(D3DRS_SRCBLEND,&src);inputState.GetRenderState(D3DRS_DESTBLEND,&dst);
        inputState.GetRenderState(D3DRS_SPECULARENABLE,&specular);
        DWORD clipPlanes=0;inputState.GetRenderState(D3DRS_CLIPPLANEENABLE,&clipPlanes);
        if(clipPlanes||!z||(!snow&&((!write&&kind!=7)||(test&&kind!=6&&kind!=7)))||specular||
           (blend&&((!snow&&fvf!=0x212&&kind!=7)||src!=D3DBLEND_SRCALPHA||dst!=D3DBLEND_INVSRCALPHA)))return false;
        D3DMATRIX view{},projection{};
        if(FAILED(inputState.GetTransform(D3DTS_VIEW,&view))||FAILED(inputState.GetTransform(D3DTS_PROJECTION,&projection))||
           std::abs(projection._34)<.00001f||std::abs(projection._44)>.00001f)return false;
        float p[PixelConstants][4]{};
        const D3DTEXTURESTAGESTATETYPE keys[]={D3DTSS_COLOROP,D3DTSS_COLORARG1,D3DTSS_COLORARG2,D3DTSS_ALPHAOP,D3DTSS_ALPHAARG1,D3DTSS_ALPHAARG2};
        const auto readsTexture=[](DWORD op,DWORD arg1,DWORD arg2) {
            return op>D3DTOP_DISABLE&&
                ((op!=D3DTOP_SELECTARG2&&(arg1&D3DTA_SELECTMASK)==D3DTA_TEXTURE)||
                 (op!=D3DTOP_SELECTARG1&&(arg2&D3DTA_SELECTMASK)==D3DTA_TEXTURE));
        };
#ifdef FENB_ENGINE_OPTIMIZATIONS
        const bool compact=performance::engineEnabled();
#else
        constexpr bool compact=false;
#endif
        bool stopped=false;
        for(DWORD stage=0;stage<3;++stage) {
            DWORD values[6]{},coord=0,transform=0,constant=0;
            if (compact && stopped) {p[stage==2?14:2+stage*2][0]=float(D3DTOP_DISABLE);continue;}
            inputState.GetTextureStageState(stage,keys[0],values);
            if (!compact || values[0]!=D3DTOP_DISABLE)
                for(int k=1;k<6;++k)inputState.GetTextureStageState(stage,keys[k],values+k);
            if(stopped)values[0]=D3DTOP_DISABLE;
            stopped|=values[0]==D3DTOP_DISABLE;
            if(!stage&&stopped)return false;
            if(values[0]!=D3DTOP_DISABLE) {
                if(values[0]<D3DTOP_SELECTARG1||values[0]>D3DTOP_ADD||values[3]>D3DTOP_ADD)return false;
                for(int k:{1,2,4,5})if(((values[k]&15)>3&&(values[k]&15)!=6)||values[k]>63)return false;
                DWORD result=0;inputState.GetTextureStageState(stage,D3DTSS_RESULTARG,&result);
                if(result!=D3DTA_CURRENT)return false;
            }
            // Static props can pass CURRENT through stage 1 with an unused UV
            // index while stage 2 still samples the projected shadow texture.
            const bool samples=!stopped&&(!stage||readsTexture(values[0],values[1],values[2])||
                                          readsTexture(values[3],values[4],values[5]));
            if(samples){
                inputState.GetTextureStageState(stage,D3DTSS_TEXCOORDINDEX,&coord);
                inputState.GetTextureStageState(stage,D3DTSS_TEXTURETRANSFORMFLAGS,&transform);
            }
            const bool generated=stage==2&&(coord&0xffff0000)==D3DTSS_TCI_CAMERASPACEPOSITION;
            if(!generated&&(coord>1||(coord==1&&fvf!=0x212)))return false;
            if(stage<2&&(transform!=D3DTTFF_DISABLE&&transform!=D3DTTFF_COUNT2))return false;
            if(stage==2&&transform) {
                DWORD count=transform&7;
                if((transform&~DWORD(D3DTTFF_PROJECTED|7))||count<2||count>4||
                   ((transform&D3DTTFF_PROJECTED)&&count<3))return false;
            }
            if(!stage&&coord)return false;
            const UINT pixel=stage==2?14:2+stage*2;
            for(int k=0;k<4;++k)p[pixel][k]=float(values[k]);
            p[pixel+1][0]=float(values[4]);p[pixel+1][1]=float(values[5]);
            if(stage&&samples) {
                Com<IDirect3DBaseTexture9> layer;device_->GetTexture(stage,layer.out());
                p[pixel+1][2]=layer.p?1.f:0.f;
                if(layer.p&&layer->GetType()!=D3DRTYPE_TEXTURE)return false;
            }
            if(stage==2) {
                p[15][3]=(transform&D3DTTFF_PROJECTED)?float(transform&7):0;
                if(!stopped){DWORD next=0;inputState.GetTextureStageState(3,D3DTSS_COLOROP,&next);if(next!=D3DTOP_DISABLE)return false;}
            }
            inputState.GetTextureStageState(stage,D3DTSS_CONSTANT,&constant);rgba(constant,p[stage==2?16:7+stage]);
        }
        DWORD factor=0;inputState.GetRenderState(D3DRS_TEXTUREFACTOR,&factor);rgba(factor,p[6]);
        // The snow shader replaces c11 and c12 with inverse view rows.
        if (!compact || !snow) for(DWORD index=0;index<8;++index) {
            BOOL enabled=FALSE;D3DLIGHT9 light{};
            if(FAILED(inputState.GetLightEnable(index,&enabled))||!enabled||FAILED(inputState.GetLight(index,&light))||light.Type!=D3DLIGHT_DIRECTIONAL)continue;
            for(int axis=0;axis<3;++axis)p[11][axis]=-light.Direction.x*view.m[0][axis]-light.Direction.y*view.m[1][axis]-light.Direction.z*view.m[2][axis];
            memcpy(p[12],&light.Diffuse,sizeof(float)*3);break;
        }
        DWORD fog=0,vertexFog=0,tableFog=0,rangeFog=0,color=0;
        inputState.GetRenderState(D3DRS_FOGENABLE,&fog);inputState.GetRenderState(D3DRS_FOGVERTEXMODE,&vertexFog);
        inputState.GetRenderState(D3DRS_FOGTABLEMODE,&tableFog);inputState.GetRenderState(D3DRS_RANGEFOGENABLE,&rangeFog);
        inputState.GetRenderState(D3DRS_FOGCOLOR,&color);rgba(color,p[9]);
        const D3DRENDERSTATETYPE fogKeys[]={D3DRS_FOGDENSITY,D3DRS_FOGSTART,D3DRS_FOGEND};
        for(int i=0;i<3;++i){DWORD bits=0;inputState.GetRenderState(fogKeys[i],&bits);memcpy(&p[10][i+1],&bits,4);}
        p[10][0]=fog?float(tableFog?tableFog:vertexFog)*(rangeFog&&!tableFog?-1.f:1.f):0;
        D3DSURFACE_DESC desc{};texture->GetLevelDesc(0,&desc);
        p[0][0]=s.materialStrength*detailWeight;p[0][1]=s.materialRelief;p[0][2]=s.materialGlints;p[0][3]=s.materialSnow;
        p[1][0]=1.f/desc.Width;p[1][1]=1.f/desc.Height;p[1][2]=snow?float(winter):float(kind);
        p[1][3]=kind==1?0.f:(kind==3||kind==6)?.012f:kind==2?.008f:.005f;
        if(snow&&!detailTexture())return false;
        const bool snowDetail=!snow&&kind==1&&detailTexture();
        const bool barkMips=!snow&&kind==6&&texture->GetLevelCount()>1;
        const bool detailed=snow||snowDetail||barkMips;
        p[13][0]=p[13][1]=6.f;
        p[13][2]=snowDetail?1.f:0.f;p[13][3]=kind==6?(barkMips?18.f:8.f):kind==3?10.f:kind==2?7.f:1.f;
        if(snow){
            constexpr float coating[][4]={
                {.39f,.69f,.08f,.77f}, // Ground
                {.36f,.69f,.09f,.69f}, // Paving
                {.29f,.66f,.36f,.39f}, // Plant
                {.28f,.65f,.34f,.66f}, // Exterior
                {.28f,.66f,.41f,.45f}, // Hedge
            };
            memcpy(p[0],coating[unsigned(winter)-1],sizeof(p[0]));
            p[1][0]=.19f;p[1][1]=.78f;
            // The negative scale projects frost in leaf UVs across hedge cards.
            p[1][3]=winter==WinterSurface::Hedge?-.12f:.09f*(floor?1.f:7.f)/128.f;
            // Use operands that stage 0 and fog do not read in the pixel shader.
            p[3][2]=winter==WinterSurface::Exterior?1.f:0.f;
            p[3][3]=winter==WinterSurface::Plant?1.f:0.f;
            p[9][3]=winter==WinterSurface::Hedge?.46f:floor?.28f:.14f;
        }
        auto &shader=snow?winterPs_:kind==7?snowPs_:barkMips?barkPs_:ps_;
        if(!shader.p&&FAILED(device_->CreatePixelShader(snow?ShaderMaterialWinterPS:kind==7?ShaderMaterialSnowPS:
                                                         barkMips?ShaderMaterialBarkPS:ShaderMaterialPS,shader.out())))return false;
        if(FAILED(device_->GetPixelShaderConstantF(0,savedPixel_[0],PixelConstants))||
           FAILED(inputState.GetRenderState(D3DRS_FOGENABLE,&savedFog_)))return false;
        for(int index=0;index<2;++index) {
            auto &saved=savedCoordinates_[index];const DWORD stage=3+index;
            if(FAILED(inputState.GetTextureStageState(stage,D3DTSS_TEXCOORDINDEX,&saved.index))||
               FAILED(inputState.GetTextureStageState(stage,D3DTSS_TEXTURETRANSFORMFLAGS,&saved.transform))||
               FAILED(inputState.GetTransform(D3DTRANSFORMSTATETYPE(D3DTS_TEXTURE0+stage),&saved.matrix))||
               FAILED(inputState.GetRenderState(D3DRENDERSTATETYPE(D3DRS_WRAP3+index),&saved.wrap)))return false;
        }
        if(FAILED(device_->GetTexture(3,savedDetail_.out())))return false;
        if(detailed) {
            for(size_t i=0;i<std::size(DetailStates);++i)
                if(FAILED(inputState.GetSamplerState(3,DetailStates[i],savedSampler_+i))){savedDetail_.out();return false;}
        }
        performance::EffectReads::invalidate();
        active_=true;
        detailMask_=coordinateMask_=0;
        changedFog_=!compact || savedFog_!=FALSE;
        // SM2a flattens the optional sample: never read a stale client binding,
        // even for materials that do not use the generated detail map.
        auto* detail=barkMips?texture:(snow||snowDetail)?detail_.p:nullptr;
        changedTexture_=!compact || savedDetail_.p!=detail;
        if(changedTexture_ && FAILED(device_->SetTexture(3,detail))){end();return false;}
        if(detailed) {
            DWORD artSrgb=FALSE,addressU=D3DTADDRESS_WRAP,addressV=D3DTADDRESS_WRAP;
            if(barkMips){inputState.GetSamplerState(0,D3DSAMP_SRGBTEXTURE,&artSrgb);
                inputState.GetSamplerState(0,D3DSAMP_ADDRESSU,&addressU);inputState.GetSamplerState(0,D3DSAMP_ADDRESSV,&addressV);}
            const DWORD values[]={addressU,addressV,D3DTEXF_LINEAR,D3DTEXF_LINEAR,D3DTEXF_LINEAR,artSrgb,0,0};
            for(size_t i=0;i<std::size(DetailStates);++i) {
                if (compact && savedSampler_[i]==values[i])continue;
                detailMask_|=1u<<i;
                if(FAILED(device_->SetSamplerState(3,DetailStates[i],values[i]))){end();return false;}
            }
        }
        D3DMATRIX identity{};identity._11=identity._22=identity._33=identity._44=1;
        if(snow){
            // Inverse native camera transform, using the winter shader's spare registers.
            for(int axis=0;axis<3;++axis){
                auto *row=p[axis==0?12:axis==1?11:13];
                row[3]=0;
                for(int i=0;i<3;++i){
                    row[i]=view.m[axis][i];
                    row[3]-=view.m[3][i]*row[i];
                }
            }
        }
        // The native vertex converter supplies view position and normal in spare coordinates.
        // It retains the original POSITION/depth calculations for coplanar terrain layers.
        for(int index=0;index<2;++index) {
            const DWORD stage=3+index;
            const auto &prior=savedCoordinates_[index];
            DWORD coords=index?D3DTSS_TCI_CAMERASPACENORMAL:D3DTSS_TCI_CAMERASPACEPOSITION;
            unsigned mask=compact ? unsigned(prior.index!=coords) |
                (unsigned(prior.transform!=D3DTTFF_COUNT3)<<1) |
                (unsigned(memcmp(&prior.matrix,&identity,sizeof(identity))!=0)<<2) |
                (unsigned(prior.wrap!=0)<<3) : 15u;
            coordinateMask_|=mask<<(index*4);
            if(((mask&1) && FAILED(device_->SetTextureStageState(stage,D3DTSS_TEXCOORDINDEX,coords)))||
               ((mask&2) && FAILED(device_->SetTextureStageState(stage,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_COUNT3)))||
               ((mask&4) && FAILED(device_->SetTransform(D3DTRANSFORMSTATETYPE(D3DTS_TEXTURE0+stage),&identity)))||
               ((mask&8) && FAILED(device_->SetRenderState(D3DRENDERSTATETYPE(D3DRS_WRAP3+index),0)))){end();return false;}
        }
        if(FAILED(device_->SetPixelShader(shader))||FAILED(device_->SetPixelShaderConstantF(0,p[0],PixelConstants))||
           (changedFog_ && FAILED(device_->SetRenderState(D3DRS_FOGENABLE,FALSE)))){end();return false;}
        return true;
    }
    void end() {
        if(!active_)return;
        if(changedTexture_)device_->SetTexture(3,savedDetail_);
        savedDetail_.out();
        if(detailMask_)for(size_t i=0;i<std::size(DetailStates);++i)
            if(detailMask_&(1u<<i))device_->SetSamplerState(3,DetailStates[i],savedSampler_[i]);
        device_->SetPixelShaderConstantF(0,savedPixel_[0],PixelConstants);
        for(int index=0;index<2;++index) {
            const auto &saved=savedCoordinates_[index];const DWORD stage=3+index;
            const unsigned mask=coordinateMask_>>(index*4);
            if(mask&1)device_->SetTextureStageState(stage,D3DTSS_TEXCOORDINDEX,saved.index);
            if(mask&2)device_->SetTextureStageState(stage,D3DTSS_TEXTURETRANSFORMFLAGS,saved.transform);
            if(mask&4)device_->SetTransform(D3DTRANSFORMSTATETYPE(D3DTS_TEXTURE0+stage),&saved.matrix);
            if(mask&8)device_->SetRenderState(D3DRENDERSTATETYPE(D3DRS_WRAP3+index),saved.wrap);
        }
        if(changedFog_)device_->SetRenderState(D3DRS_FOGENABLE,savedFog_);
        device_->SetPixelShader(nullptr);active_=false;
    }
};
