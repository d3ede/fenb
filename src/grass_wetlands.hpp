#pragma once
#include "common.hpp"
#include <array>
#include <cstdio>
#include <cstring>

// Native water can be submitted after translucent foliage has already forced
// grass to draw. Read the small patch table independently of draw order.
namespace wetlands {
constexpr int TileSize=512, PatchSize=32, CellSize=8, Side=2*TileSize/CellSize;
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
// guess a world from overlapping coordinates or apply Madrigal plants elsewhere.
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
struct Marker { float x,y,z; };
struct Tile {
    int x=-1,z=-1;
    std::array<BYTE,256> water{};
    std::vector<Marker> plants;

    void load(const std::wstring &root,int tx,int tz,unsigned world) {
        x=tx;z=tz;water.fill(0);plants.clear();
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
        bool wet=false;
        for(int i=0;i<256;++i) {
            // Low bits are the type. The upper bits select the animation.
            if((patches[i][1]&3)==2)water[i]=patches[i][0];
            wet|=water[i]!=0;
        }
        if(!wet||world!=1||fseek(f.get(),256,SEEK_CUR))return;
        const int layers=fgetc(f.get());
        constexpr long layerBytes=2+256*4+128*128*4;
        unsigned count=0;
        if(layers<1||layers>64||fseek(f.get(),layers*layerBytes,SEEK_CUR)||
           fread(&count,4,1,f.get())!=1||count>20000)return;
        // Only read static placements, skipping all layer textures and meshes.
        for(unsigned i=0;i<count;++i) {
            struct Object { unsigned type,pad[4];float x,y,z,scale[3];unsigned kind,id,tail[3]; } obj;
            static_assert(sizeof(Object)==64);
            if(fread(&obj,sizeof(obj),1,f.get())!=1){plants.clear();return;}
            if(obj.type||obj.kind||!(obj.x>=0&&obj.x<=128&&obj.z>=0&&obj.z<=128&&obj.y>=0&&obj.y<=255))continue;
            // HarPlant08/11 and HarTree01, or Darkon's MaTaPrLongGrass and MaTaPrBracken.
            if(obj.id==1021||obj.id==1024||obj.id==1033||obj.id==549||obj.id==555)
                plants.push_back({tx*TileSize+4*obj.x,obj.y,tz*TileSize+4*obj.z});
        }
    }
};

struct Field {
    // Red holds the water plane over this patch. Green is the level of a
    // nearby vegetated pool, including its dry banks. Zero means absent.
    std::array<DWORD,Side*Side> pixels{};
    bool wet=false,marsh=false;
    void build(const std::array<Tile,4> &tiles,int left,int top) {
        *this={};
        auto level=[&](int x,int z)->int {
            if(x<0||z<0)return 0;
            const auto &tile=tiles[((z/TileSize)&1)*2+((x/TileSize)&1)];
            if(tile.x!=x/TileSize||tile.z!=z/TileSize)return 0;
            return tile.water[(z%TileSize)/PatchSize*16+(x%TileSize)/PatchSize];
        };
        for(int j=0;j<Side;++j)for(int i=0;i<Side;++i){
            const int x=left+i*CellSize+CellSize/2,z=top+j*CellSize+CellSize/2;
            const int water=level(x,z);
            pixels[j*Side+i]=DWORD(water)<<16;
            wet|=water>0;
        }
        // Limit the new species to connected shallow pools. An isolated
        // water square, a dry fern or a different floor cannot seed a marsh.
        for(const auto &tile:tiles)for(const auto &p:tile.plants) {
            const int cx=int(p.x)/PatchSize,cz=int(p.z)/PatchSize;
            int count=0,sum=0;
            for(int j=cz-2;j<=cz+2;++j)for(int i=cx-2;i<=cx+2;++i){
                const int y=level(i*PatchSize,j*PatchSize);
                if(y&&std::abs(p.y-y)<=2){++count;sum+=y;}
            }
            if(count<10)continue;
            const int y=(sum+count/2)/count;
            constexpr int radius=56;
            for(int j=std::max(0,(int(p.z)-top-radius)/CellSize);j<Side&&j*CellSize<=p.z-top+radius;++j)
                for(int i=std::max(0,(int(p.x)-left-radius)/CellSize);i<Side&&i*CellSize<=p.x-left+radius;++i) {
                    const float dx=left+(i+.5f)*CellSize-p.x,dz=top+(j+.5f)*CellSize-p.z;
                    if(dx*dx+dz*dz>radius*radius)continue;
                    auto &v=pixels[j*Side+i];
                    v=(v&0xff0000u)|(DWORD(y)<<8);
                    marsh=true;
                }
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
        // Keep at least 256 units around the player for grass (100),
        // plant clusters (56) and their water neighbourhood (up to 96).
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
