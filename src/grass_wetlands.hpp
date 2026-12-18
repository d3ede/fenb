#pragma once
#include "common.hpp"
#include <array>
#include <cstdio>
#include <cstring>

// Native water can be submitted after translucent foliage has already forced
// grass to draw. Read the small patch table independently of draw order.
namespace wetlands {
constexpr int TileSize=512, PatchSize=32, CellSize=4, Side=2*TileSize/CellSize;
inline float patchRoll(int i,int j) {
    unsigned v=unsigned(i)*0x9e3779b9u+unsigned(j)*0x85ebca6bu;
    v=(v^(v>>16))*0x7feb352du;
    return float((v^(v>>15))&65535)/65535.f;
}
// Sample in world space so the clearings keep their shape at any density.
inline float patchNoise(float x,float z) {
    const int ix=int(std::floor(x)),iz=int(std::floor(z));
    auto smooth=[](float f){return f*f*(3-2*f);};
    const float u=smooth(x-ix),v=smooth(z-iz);
    return std::lerp(std::lerp(patchRoll(ix,iz),patchRoll(ix+1,iz),u),
                     std::lerp(patchRoll(ix,iz+1),patchRoll(ix+1,iz+1),u),v);
}
inline bool grows(float x,float z) {
    // Long broken ribbons with smaller lobes and sparse outliers at the edges.
    const float large=patchNoise(.127f*x+.083f*z,.172f*x-.294f*z);
    const float small=patchNoise(.51f*x,.51f*z);
    // Sample a separate roll per candidate. Thin the densest stands and
    // leave scattered tufts in clearings without overriding the soil mask.
    const float chance=std::clamp(.53f+1.55f*(large-.5f)+1.05f*(small-.5f),.08f,.88f);
    return patchRoll(int(std::floor(8*x)),int(std::floor(8*z)))<chance;
}
// Supported v3 landscapes with four world units per grid interval. Never
// guess a world from overlapping coordinates or apply Madrigal layers elsewhere.
inline const wchar_t *landscape(unsigned id) {
    switch(id){
    case 1:return L"WdMadrigal";
    case 2:return L"WdKebaras";
    case 3:return L"WdCisland";
    case 4:return L"WdRartesia";
    case 5:return L"WdDarkRartesia";
    case 22:return L"WdHeaven02";
    case 124:return L"DuRustia";
    case 125:return L"DuRustia_1";
    case 126:return L"DuBehamah";
    case 129:return L"DuUpresia";
    case 130:return L"DuKalgas";
    case 131:return L"DuHerneos";
    case 133:return L"DuUpresia_1";
    case 134:return L"DuHerneos_1";
    case 200:return L"DuFlMas";
    case 201:return L"DuDaDk";
    case 204:return L"DuSaTemple";
    case 208:return L"WdArena";
    case 211:return L"WdQuiz";
    case 233:return L"WdFwc";
    default:return nullptr;
    }
}
constexpr int Cells=TileSize/CellSize, Span=PatchSize/CellSize;
struct Ground {
    BYTE marsh=0,meadow=0;
};
struct Tile {
    int x=-1,z=-1;
    std::array<BYTE,256> water{};
    std::vector<Ground> ground;

    void readGround(FILE *file) {
        const int layers=fgetc(file);
        if(layers<1||layers>64)return;
        constexpr long flags=256*4, bytes=Cells*Cells*4;
        const long start=ftell(file);
        if(start<0)return;
        // Layer IDs are local to Madrigal. Shared layers also occur in
        // unrelated regions, so identify each texture set before using it.
        WORD ids[64]{};
        for(int i=0;i<layers;++i){
            if(fread(ids+i,2,1,file)!=1||fseek(file,flags+bytes,SEEK_CUR))return;
        }
        auto has=[&](int id){return std::find(ids,ids+layers,id)!=ids+layers;};
        if(!has(86)&&!has(59)&&!has(84)&&!has(85)&&!has(89))return;
        std::vector<BYTE> rgba(bytes);
        // A palette can contain traces left by the terrain editor. Require
        // at least one full texel of accumulated paint for each signature.
        auto painted=[&](int id){
            for(int i=0;i<layers;++i)if(ids[i]==id){
                if(fseek(file,start+i*(2+flags+bytes)+2+flags,SEEK_SET)||
                   fread(rgba.data(),bytes,1,file)!=1)return false;
                int sum=0;
                for(int k=3;k<bytes;k+=4)if((sum+=rgba[k])>=255)return true;
            }
            return false;
        };
        // The vine forest in Darkon 3 uses the 67/82/85 set without 86.
        const bool darkon=painted(86)||(painted(82)&&painted(67)&&painted(85));
        const bool tenetar=painted(57)&&painted(59);
        if(fseek(file,start,SEEK_SET))return;
        std::vector<Ground> mask(Cells*Cells);
        for(int i=0;i<layers;++i){
            const int id=ids[i];
            const bool marsh=(darkon&&(id==84||id==85||id==86))||
                             (tenetar&&(id==3||id==57||id==59));
            const bool meadow=id==0||id==89||id==84||id==85;
            if(!marsh&&!meadow){
                if(fseek(file,2+flags+bytes,SEEK_CUR))return;
                continue;
            }
            if(fseek(file,2+flags,SEEK_CUR)||fread(rgba.data(),bytes,1,file)!=1)return;
            // Blend maps store additive weights, including the first layer.
            for(int k=0;k<Cells*Cells;++k){
                auto &v=marsh?mask[k].marsh:mask[k].meadow;
                v=BYTE(std::min(255,v+rgba[4*k+3]));
            }
        }
        ground.swap(mask);
    }

    void load(const std::wstring &root,int tx,int tz,unsigned world) {
        x=tx;z=tz;water.fill(0);ground.clear();
        if(tx<0||tz<0||tx>=30||tz>=30)return;
        wchar_t suffix[20]{};
        swprintf_s(suffix,L"%02d-%02d.lnd",tx,tz);
        const auto name=landscape(world);
        if(!name)return;
        const auto path=root+L"World\\"+name+L"\\"+name+suffix;
        std::unique_ptr<FILE,decltype(&fclose)> f(_wfopen(path.c_str(),L"rb"),fclose);
        int header[3]{};
        BYTE patches[256][2]{};
        if(!f||fread(header,sizeof(header),1,f.get())!=1||header[0]!=3||header[1]!=tx||header[2]!=tz||
           fseek(f.get(),129*129*4,SEEK_CUR)||fread(patches,sizeof(patches),1,f.get())!=1)return;
        for(int i=0;i<256;++i) {
            // Low bits are the type. The upper bits select the animation.
            if((patches[i][1]&3)==2)water[i]=patches[i][0];
        }
        if(world==1&&!fseek(f.get(),256,SEEK_CUR))readGround(f.get());
    }
};

struct Field {
    // Red holds the exact plane for water rejection. Green independently
    // selects the species using the local texture weights.
    std::vector<DWORD> pixels;
    bool wet=false,marsh=false;
    void build(const std::array<Tile,4> &tiles,int left,int top) {
        wet=marsh=false;
        pixels.assign(Side*Side,0);
        std::vector<BYTE> influence(Side*Side);
        for(const auto &tile:tiles){
            const int x=(tile.x*TileSize-left)/CellSize,z=(tile.z*TileSize-top)/CellSize;
            if(x<0||z<0||x>=Side||z>=Side)continue;
            for(int j=0;j<Cells;++j)for(int i=0;i<Cells;++i){
                const int k=(z+j)*Side+x+i;
                const auto water=tile.water[j/Span*16+i/Span];
                wet|=water!=0;
                pixels[k]=DWORD(water)<<16;
                if(tile.ground.empty())continue;
                const auto g=tile.ground[j*Cells+i];
                pixels[k]|=(DWORD(g.marsh)<<8)|g.meadow;
                influence[k]=g.marsh;
                marsh|=g.marsh!=0;
            }
        }
        // A shared meadow texture can bridge gaps in painted marsh soil,
        // but cannot seed a marsh. Fade across 16 texels (64 world units).
        if(marsh)for(int pass:{1,-1}){
            for(int row=0;row<Side;++row)for(int col=0;col<Side;++col){
                const int n=row*Side+col,k=pass==1?n:Side*Side-1-n;
                int v=influence[k];
                if(col)v=std::max(v,influence[k-pass]-16);
                if(row){
                    v=std::max(v,influence[k-pass*Side]-16);
                    if(col)v=std::max(v,influence[k-pass*(Side+1)]-23);
                    if(col+1<Side)v=std::max(v,influence[k-pass*(Side-1)]-23);
                }
                influence[k]=BYTE(v);
            }
        }
        for(int k=0;k<Side*Side;++k){
            const int base=(pixels[k]>>8)&255,shared=pixels[k]&255;
            const int edge=std::min(255,2*int(influence[k]));
            // Small interleaved layers (such as 65/67 inside 84) must not
            // switch isolated tufts back to meadow. Bridge two texels on
            // any grass-eligible ground. The terrain coverage still rejects
            // bare dirt, paving and steep slopes.
            const int core=std::clamp((int(influence[k])-144)*4,0,255);
            const int weight=std::max(core,std::min(255,base+(shared*edge+127)/255));
            pixels[k]=(pixels[k]&0xff0000u)|(DWORD(weight)<<8);
        }
    }
};

struct Bounds {
    int left=INT_MAX,top=INT_MAX,right=INT_MIN,bottom=INT_MIN;
    void add(int x,int z) {
        left=std::min(left,x);top=std::min(top,z);
        right=std::max(right,x+CellSize);bottom=std::max(bottom,z+CellSize);
    }
    bool nearby(float x,float z,float radius) const {
        return x+radius>=left&&x-radius<=right&&z+radius>=top&&z-radius<=bottom;
    }
};

struct Cache {
    std::array<Tile,4> tiles;
    Com<IDirect3DTexture9> texture;
    int x=-1,z=-1;
    Bounds water,banks;
    unsigned world=0;
    void reset(){texture.out();x=z=-1;tiles={};world=0;}
    void update(IDirect3DDevice9 *device,const std::wstring &root,unsigned id,float px,float pz) {
        if(world!=id){reset();world=id;}
        // Keep at least 256 units around the player for grass (100)
        // and the terrain texture transition (64).
        const int tx=int(px+TileSize/2)/TileSize-1,tz=int(pz+TileSize/2)/TileSize-1;
        const int left=tx*TileSize,top=tz*TileSize;
        if(left==x&&top==z)return;
        x=left;z=top;texture.out();
        for(int j=tz;j<=tz+1;++j)
            for(int i=tx;i<=tx+1;++i) {
                auto &tile=tiles[(j&1)*2+(i&1)];
                if(tile.x!=i||tile.z!=j)tile.load(root,i,j,world);
            }
        Field field;
        field.build(tiles,x,z);
        if(!field.wet&&!field.marsh)return;
        Com<IDirect3DTexture9> staging,target;
        if(FAILED(device->CreateTexture(Side,Side,1,0,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,staging.out(),nullptr))||
           FAILED(device->CreateTexture(Side,Side,1,0,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,target.out(),nullptr)))return;
        D3DLOCKED_RECT lock{};
        if(FAILED(staging->LockRect(0,&lock,nullptr,0)))return;
        for(int j=0;j<Side;++j)memcpy(static_cast<BYTE *>(lock.pBits)+j*lock.Pitch,field.pixels.data()+j*Side,Side*4);
        if(FAILED(staging->UnlockRect(0))||FAILED(device->UpdateTexture(staging,target)))return;
        std::swap(texture.p,target.p);
        water={};banks={};
        for(int j=0;j<Side;++j)for(int i=0;i<Side;++i){
            const auto v=field.pixels[j*Side+i];
            if(v)water.add(x+i*CellSize,z+j*CellSize);
            if(v&0xff00)banks.add(x+i*CellSize,z+j*CellSize);
        }
    }
};
}
