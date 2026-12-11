#pragma once
#include "settings.hpp"
#include "understory.hpp"
#include "scene_tags.hpp"
#include "generated/summer_catalog.hpp"
#include "generated/trees.hpp"
#include "generated/material_catalog.hpp"
#include <bcrypt.h>
#include <filesystem>

// Reversible per-draw replacement. The client's files and seasonal world data remain untouched.
class SeasonFX {
    IDirect3DDevice9 *device_;
    std::wstring directory_;
    std::array<Com<IDirect3DTexture9>,std::size(SummerAssets)> textures_;
    std::array<bool,std::size(SummerAssets)> attempted_{};
    Com<IDirect3DBaseTexture9> saved_;
    BCRYPT_ALG_HANDLE hash_=nullptr;
    size_t bytes_=0;
    unsigned identify(IDirect3DTexture9 *texture) {
        unsigned id=0;DWORD size=sizeof(id);
        if(SUCCEEDED(texture->GetPrivateData(SeasonTag,&id,&size))&&size==sizeof(id))return id<=textures_.size()?id:0;
        D3DSURFACE_DESC d{};
        if(FAILED(texture->GetLevelDesc(0,&d))||d.Pool!=D3DPOOL_MANAGED||d.Usage)return 0;
        bool candidate=false;for(auto &a:SummerAssets)candidate|=a.width==d.Width&&a.height==d.Height;
        if(!candidate)return 0;
        unsigned pitch=d.Width*4,rows=d.Height;
        if(d.Format==D3DFMT_DXT1||d.Format==D3DFMT_DXT3||d.Format==D3DFMT_DXT5){rows=(d.Height+3)/4;pitch=(d.Width+3)/4*(d.Format==D3DFMT_DXT1?8:16);}
        else if(d.Format==D3DFMT_A1R5G5B5||d.Format==D3DFMT_A4R4G4B4||d.Format==D3DFMT_R5G6B5)pitch=d.Width*2;
        else if(d.Format!=D3DFMT_A8R8G8B8&&d.Format!=D3DFMT_X8R8G8B8)return 0;
        if(!hash_&&BCryptOpenAlgorithmProvider(&hash_,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return 0;
        D3DLOCKED_RECT lock{};if(FAILED(texture->LockRect(0,&lock,nullptr,D3DLOCK_READONLY)))return 0;
        BCRYPT_HASH_HANDLE hash=nullptr;unsigned char digest[32]{};
        bool ok=BCryptCreateHash(hash_,&hash,nullptr,0,nullptr,0,0)>=0;
        for(unsigned row=0;ok&&row<rows;++row)ok=BCryptHashData(hash,(PUCHAR)lock.pBits+row*lock.Pitch,pitch,0)>=0;
        ok=ok&&BCryptFinishHash(hash,digest,32,0)>=0;
        if(hash)BCryptDestroyHash(hash);texture->UnlockRect(0);if(!ok)return 0;
        auto entry=std::lower_bound(std::begin(SummerIdentities),std::end(SummerIdentities),digest,
            [](const SummerIdentity &a,const unsigned char *b){return memcmp(a.hash,b,32)<0;});
        if(entry!=std::end(SummerIdentities)&&!memcmp(entry->hash,digest,32))id=entry->asset+1;
        texture->SetPrivateData(SeasonTag,&id,sizeof(id),0);return id;
    }
public:
    SeasonFX(IDirect3DDevice9 *device,std::wstring directory):device_(device),directory_(std::move(directory)){}
    ~SeasonFX(){invalidate();if(hash_)BCryptCloseAlgorithmProvider(hash_,0);}
    void end(){if(saved_.p){device_->SetTexture(0,saved_);saved_.out();}}
    void invalidate(){end();for(auto &t:textures_)t.out();attempted_.fill(false);bytes_=0;}
    void beginFrame(bool enabled){if(!enabled)invalidate();}
    size_t bytes()const{return bytes_;}
    bool begin(const Settings &s,bool flaris) {
        if(saved_.p||!s.enabled||!s.flarisSummer||!flaris)return false;
        DWORD fvf=0,z=0;D3DMATRIX projection{};
        Com<IDirect3DVertexShader9> vs;Com<IDirect3DPixelShader9> ps;
        if(FAILED(device_->GetFVF(&fvf))||(fvf!=0x112&&fvf!=0x212)||
           FAILED(device_->GetRenderState(D3DRS_ZENABLE,&z))||!z||
           FAILED(device_->GetTransform(D3DTS_PROJECTION,&projection))||std::abs(projection._34)<.00001f||
           std::abs(projection._44)>.00001f||FAILED(device_->GetVertexShader(vs.out()))||vs.p||
           FAILED(device_->GetPixelShader(ps.out()))||ps.p)return false;
        Com<IDirect3DBaseTexture9> original;
        if(FAILED(device_->GetTexture(0,original.out()))||!original.p||original->GetType()!=D3DRTYPE_TEXTURE)return false;
        const unsigned id=identify(static_cast<IDirect3DTexture9 *>(original.p));if(!id)return false;
        auto &target=textures_[id-1];const auto &asset=SummerAssets[id-1];
        if(!attempted_[id-1]) {
            attempted_[id-1]=true;
            const auto bytes=understory::ReadFile((std::filesystem::path(directory_)/asset.file).wstring(),1024*1024);
            if(understory::UploadTexture(device_,bytes,target)) {
                bytes_+=bytes.size()-128;
                // Replacement DDS uses DEFAULT pool; retain the exact native material classification.
                const unsigned grass=asset.kind;target->SetPrivateData(GrassTag,&grass,sizeof(grass),0);
                {
                    if(!hash_)BCryptOpenAlgorithmProvider(&hash_,BCRYPT_SHA256_ALGORITHM,nullptr,0);
                    unsigned char digest[32]{};BCRYPT_HASH_HANDLE hash=nullptr;
                    DWORD header[32]{};memcpy(header,bytes.data(),128);
                    const unsigned pitch=(header[4]+3)/4*(header[21]==D3DFMT_DXT1?8:16);
                    const unsigned rows=(header[3]+3)/4;
                    if(BCryptCreateHash(hash_,&hash,nullptr,0,nullptr,0,0)>=0) {
                        if(BCryptHashData(hash,const_cast<PUCHAR>(bytes.data()+128),pitch*rows,0)>=0&&BCryptFinishHash(hash,digest,32,0)>=0) {
                            for(const auto &identity:TreeIdentities)if(!memcmp(identity.hash,digest,32)) {
                                const unsigned tree=identity.asset+1;target->SetPrivateData(TreeTag,&tree,sizeof(tree),0);break;
                            }
                            for(const auto &identity:MaterialIdentities)if(!memcmp(identity.hash,digest,32)) {
                                const unsigned material=identity.kind|(unsigned(identity.winter)<<8);
                                target->SetPrivateData(MaterialTag,&material,sizeof(material),0);break;
                            }
                        }
                        BCryptDestroyHash(hash);
                    }
                }
            }
        }
        if(!target.p||FAILED(device_->SetTexture(0,target)))return false;
        saved_.p=original.p;original.p=nullptr;return true;
    }
};
