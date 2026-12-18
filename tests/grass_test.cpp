#include "grass.hpp"
#include "grass_bounds.hpp"
#include "gdiplus_compat.hpp"
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <filesystem>

#define CHECK(x) do{if(!(x)){printf("FAIL %d: %s\n",__LINE__,#x);return 1;}}while(0)
namespace {
constexpr UINT Width=1000,Height=700;
D3DMATRIX Identity(){D3DMATRIX m{};m._11=m._22=m._33=m._44=1;return m;}
struct Vertex{float x,y,z,nx,ny,nz,u,v,a,b;};
float Tilt=0;
float Ground(float x,float z){return .45f*std::sin(x*.19f)+.25f*std::cos(z*.23f)+Tilt*x;}
std::vector<DWORD> Read(IDirect3DDevice9 *d){
    Com<IDirect3DSurface9> target,read,resolved;d->GetRenderTarget(0,target.out());
    D3DSURFACE_DESC desc{};target->GetDesc(&desc);
    if(desc.MultiSampleType!=D3DMULTISAMPLE_NONE){
        if(FAILED(d->CreateRenderTarget(Width,Height,desc.Format,D3DMULTISAMPLE_NONE,0,FALSE,resolved.out(),nullptr))||FAILED(d->StretchRect(target,nullptr,resolved,nullptr,D3DTEXF_NONE)))return {};
        std::swap(target.p,resolved.p);
    }
    if(FAILED(d->CreateOffscreenPlainSurface(Width,Height,D3DFMT_X8R8G8B8,D3DPOOL_SYSTEMMEM,read.out(),nullptr))||FAILED(d->GetRenderTargetData(target,read)))return {};
    D3DLOCKED_RECT lock{};if(FAILED(read->LockRect(&lock,nullptr,D3DLOCK_READONLY)))return {};
    std::vector<DWORD> p(Width*Height);for(UINT y=0;y<Height;++y)memcpy(p.data()+y*Width,(BYTE *)lock.pBits+y*lock.Pitch,Width*4);read->UnlockRect();return p;
}
bool Save(const std::vector<DWORD> &pixels,const wchar_t *path){
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    UINT n=0,size=0;Gdiplus::GetImageEncodersSize(&n,&size);std::vector<BYTE> bytes(size);auto *enc=(Gdiplus::ImageCodecInfo *)bytes.data();Gdiplus::GetImageEncoders(n,size,enc);CLSID png{};
    for(UINT i=0;i<n;++i)if(!wcscmp(enc[i].MimeType,L"image/png"))png=enc[i].Clsid;
    Gdiplus::Bitmap image(Width,Height,Width*4,PixelFormat32bppRGB,(BYTE *)pixels.data());return image.Save(path,&png,nullptr)==Gdiplus::Ok;
}
unsigned Delta(const std::vector<DWORD> &a,const std::vector<DWORD> &b){unsigned result=0;
    if(a.size()!=b.size()||a.empty())return 999;
    for(size_t i=0;i<a.size();++i)for(unsigned shift:{0u,8u,16u})result=std::max(result,unsigned(std::abs(int((a[i]>>shift)&255)-int((b[i]>>shift)&255))));return result;
}
}
struct GrassFXFixture {
    static void tileWater(GrassFX &g,bool enabled){
        g.plantDirectory_=enabled?L"artifacts\\grass-test-empty\\":L"";
        g.wetlands_.reset();
        if(enabled){
            g.wetlands_.world=1;
            auto &tile=g.wetlands_.tiles[0];
            tile.x=tile.z=0;
            tile.water[0]=1;
        }
    }
    static void winter(GrassFX &g,bool value){g.winter_=value;}
    static bool winter(const GrassFX &g){return g.winter_;}
    static bool started(const GrassFX &g){return g.started_;}
    static bool failed(const GrassFX &g){return g.failed_;}
    static unsigned kind(GrassFX &g,IDirect3DTexture9 *texture){return g.classify(texture);}
    static UINT count(const GrassFX &g){UINT n=0;for(auto &b:g.bands_)n+=b.count;return n;}
    static UINT visible(const GrassFX &g){UINT n=0;for(auto &b:g.bands_)n+=b.visible;return n;}
    static UINT bladeVertices(const GrassFX &g){return g.bands_[0].vertices;}
    static bool hasLeafArt(const GrassFX &g){return g.leafArt_.p&&g.winterArt_.p;}
    static bool hasOriginalModel(const GrassFX &g){for(const auto &b:g.bands_)if(b.vertices!=720||b.triangles!=720)return false;return true;}
    static bool understory(const GrassFX &g){return g.understoryFrame_&&!g.plantProgramsFailed_&&g.rendered_;}
    static bool drifts(const GrassFX &g){return g.snowFrame_&&!g.snowFailed_&&g.snowRendered_;}
    static unsigned bushVarieties(const GrassFX &g){
        return unsigned(std::count_if(g.bushVarietyTextures_.begin(),g.bushVarietyTextures_.end(),
                                      [](const auto &art){return art.p!=nullptr;}));
    }
    static unsigned berryTriangles(const GrassFX &g){
        return g.plants_[1].berryTriangles;
    }
    static float plantAmbient(const GrassFX &g){return g.plantAmbient_[0];}
    static float groundAmbient(const GrassFX &g){return g.groundAmbient_[0];}
    static unsigned imprintCount(const GrassFX &g){return g.snowImprintCount_;}
    static void swapSnowProgram(GrassFX &g,Com<IDirect3DPixelShader9> &program){std::swap(g.snowPS_.p,program.p);}
    static std::vector<float> pressureSegment(GrassFX &g,const float (&a)[3],const float (&b)[3]){
        const auto saved=g.snowImprints_;const auto count=g.snowImprintCount_;
        g.snowImprintCount_=2;const auto now=GetTickCount64();
        g.snowImprints_[0]={b[0],b[2],b[1],now};g.snowImprints_[1]={a[0],a[2],a[1],now};
        const bool ok=g.drawSnowPressure();g.snowImprints_=saved;g.snowImprintCount_=count;
        Com<IDirect3DSurface9> read;
        if(!ok||FAILED(g.device_->CreateOffscreenPlainSurface(g.SnowPressureResolution,g.SnowPressureResolution,
                D3DFMT_R32F,D3DPOOL_SYSTEMMEM,read.out(),nullptr))||FAILED(g.device_->GetRenderTargetData(g.snowPressureSurface_,read)))return {};
        D3DLOCKED_RECT lock{};if(FAILED(read->LockRect(&lock,nullptr,D3DLOCK_READONLY)))return {};
        std::vector<float> values(g.SnowPressureResolution*g.SnowPressureResolution);
        for(unsigned row=0;row<g.SnowPressureResolution;++row)memcpy(values.data()+row*g.SnowPressureResolution,
            static_cast<BYTE *>(lock.pBits)+row*lock.Pitch,g.SnowPressureResolution*4);
        read->UnlockRect();return values;
    }
    static float pressureAt(const GrassFX &g,const std::vector<float> &values,float x,float z){
        const auto px=unsigned(std::clamp(.5f+(x-g.map_[0])/(2*g.map_[2]),0.f,.999f)*g.SnowPressureResolution);
        const auto py=unsigned(std::clamp(.5f-(z-g.map_[1])/(2*g.map_[2]),0.f,.999f)*g.SnowPressureResolution);
        return values[py*g.SnowPressureResolution+px];
    }
    static void updateImprints(GrassFX &g,uint64_t now){g.updateSnowImprints(now);}
    static std::array<float,3> imprint(const GrassFX &g,unsigned i){const auto &p=g.snowImprints_[i];return {p.x,p.y,p.z};}
    static std::array<float,2> center(const GrassFX &g){return {g.map_[0],g.map_[1]};}
    static size_t queued(const GrassFX &g){return g.pending_.size();}
    static float contact(GrassFX &g,float x,float z){
        Com<IDirect3DSurface9> read;
        if(FAILED(g.device_->CreateOffscreenPlainSurface(g.resolution_,g.resolution_,D3DFMT_R32F,D3DPOOL_SYSTEMMEM,read.out(),nullptr))||
            FAILED(g.device_->GetRenderTargetData(g.contactSurface_,read)))return -1;
        const UINT px=UINT(std::clamp((x-g.map_[0])/(2*g.map_[2])+.5f,0.f,.999f)*g.resolution_);
        const UINT py=UINT(std::clamp(.5f-(z-g.map_[1])/(2*g.map_[2]),0.f,.999f)*g.resolution_);
        D3DLOCKED_RECT lock{};float value=-1;
        if(SUCCEEDED(read->LockRect(&lock,nullptr,D3DLOCK_READONLY))){memcpy(&value,(BYTE *)lock.pBits+py*lock.Pitch+px*4,4);read->UnlockRect();}
        return value;
    }
    static std::array<float,4> surface(GrassFX &g,float x,float z){
        std::array<float,4> v{};Com<IDirect3DSurface9> read;
        if(FAILED(g.device_->CreateOffscreenPlainSurface(g.resolution_,g.resolution_,D3DFMT_A32B32G32R32F,D3DPOOL_SYSTEMMEM,read.out(),nullptr))||
            FAILED(g.device_->GetRenderTargetData(g.groundSurface_,read)))return v;
        UINT px=UINT(std::clamp((x-g.map_[0])/(2*g.map_[2])+.5f,0.f,.999f)*g.resolution_);
        UINT py=UINT(std::clamp(.5f-(z-g.map_[1])/(2*g.map_[2]),0.f,.999f)*g.resolution_);
        D3DLOCKED_RECT lock{};if(SUCCEEDED(read->LockRect(&lock,nullptr,D3DLOCK_READONLY))){memcpy(v.data(),(BYTE *)lock.pBits+py*lock.Pitch+px*16,16);read->UnlockRect();}return v;
    }
};
int main(int argc,char **argv){
    setvbuf(stdout,nullptr,_IONBF,0);
    {
        std::array<wetlands::Tile,4> tiles;
        auto &west=tiles[0],&east=tiles[1];
        west.x=west.z=east.z=0;east.x=1;
        // Miniature v3 layer stacks. The same meadow and clay also appear
        // outside wetland palettes. Only painted layers count as seeds.
        auto paint=[](wetlands::Tile &tile,WORD first,WORD second,int forest=-1){
            std::filesystem::create_directories("artifacts/grass-test-empty");
            std::unique_ptr<FILE,decltype(&fclose)> f(fopen("artifacts/grass-test-empty/ground.bin","w+bD"),fclose);
            if(!f)return false;
            fputc(forest<0?3:4,f.get());
            std::vector<DWORD> layer(256+128*128);
            for(WORD id:{WORD(0),first,second}){
                fwrite(&id,2,1,f.get());
                for(int i=0;i<128*128;++i){
                    const int x=i%128;
                    const int alpha=id==0?(x<64?255:0):id==first?(x<64?0:170):(x<64?0:85);
                    layer[256+i]=DWORD(alpha)<<24;
                }
                fwrite(layer.data(),4,layer.size(),f.get());
            }
            if(forest>=0){
                const WORD id=82;
                fwrite(&id,2,1,f.get());
                std::fill(layer.begin(),layer.end(),0);
                layer[256]=DWORD(forest)<<24;
                fwrite(layer.data(),4,layer.size(),f.get());
            }
            rewind(f.get());
            tile.readGround(f.get());
            return true;
        };
        CHECK(paint(west,59,57)&&paint(east,85,86));
        wetlands::Field field;
        auto pixel=[&](int x,int z){return field.pixels[z/4*wetlands::Side+x/4];};
        field.build(tiles,0,0);
        CHECK(!field.wet&&field.marsh);
        CHECK(pixel(460,80)==0xff00&&pixel(900,80)==0xff00);
        CHECK(pixel(516,80)==0xff00&&pixel(572,80)==0);
        CHECK(pixel(556,80)>0&&pixel(556,80)<0xff00);
        // A small gap in the layer stack should not create a bright tuft.
        east.ground[20*128+96]={};
        field.build(tiles,0,0);
        CHECK(pixel(896,80)==0xff00);
        const auto dry=field.pixels;
        east.water.fill(52);
        field.build(tiles,0,0);
        CHECK(field.wet&&pixel(516,80)==0x34ff00&&pixel(572,80)==0x340000);
        for(size_t i=0;i<dry.size();++i)CHECK((field.pixels[i]&0xff00)==dry[i]);
        CHECK(paint(west,59,85)&&paint(east,85,84));
        field.build(tiles,0,0);
        CHECK(!field.marsh&&pixel(516,80)==0x340000);
        CHECK(paint(east,85,67,8)&&east.ground[100].marsh==0);
        CHECK(paint(east,85,67,255)&&east.ground[100].marsh==170);
        // Most 3x3 neighbourhoods should mix grass and open ground.
        // Keep some intact stands and clearings on both banks.
        for(const auto &[cx,cz]:{std::pair{6420,6424},std::pair{3306,3874}}){
            int bare=0,dense=0;
            for(int z=-24;z<24;++z)for(int x=-24;x<24;++x){
                int occupied=0;
                for(int j=0;j<3;++j)for(int i=0;i<3;++i)
                    occupied+=wetlands::grows(cx+x+i*.6f,cz+z+j*.6f);
                bare+=occupied==0;
                dense+=occupied==9;
            }
            constexpr int limit=48*48/8;
            CHECK(bare>100&&bare<limit&&dense>100&&dense<limit);
        }
    }
    bool msaa=false,mixed=false,understoryOnly=false;const char *assets=nullptr,*proxy=nullptr;
    for(int arg=1;arg<argc;++arg){if(!strcmp(argv[arg],"--msaa"))msaa=true;else if(!strcmp(argv[arg],"--mixed"))mixed=true;else if(!strcmp(argv[arg],"--understory"))understoryOnly=true;else if(!strcmp(argv[arg],"--proxy")&&arg+1<argc)proxy=argv[++arg];else assets=argv[arg];}
    if(understoryOnly)CHECK(assets);
    Gdiplus::GdiplusStartupInput startup;ULONG_PTR token;Gdiplus::GdiplusStartup(&token,&startup,nullptr);
    WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"FENBGrass";RegisterClassW(&wc);
    auto window=CreateWindowW(wc.lpszClassName,L"FENB grass",WS_OVERLAPPEDWINDOW,0,0,Width,Height,nullptr,nullptr,wc.hInstance,nullptr);
    Com<IDirect3D9> root;
    std::wstring proxyConfig;
    auto writeProxyConfig=[&](bool grass,int style,bool understory=false){
        FILE *file=_wfopen(proxyConfig.c_str(),L"wb");
        if(!file)return false;
        const int written=fprintf(file,"[General]\nenabled=1\nopen_on_start=0\nunlock_fps=0\n[Bloom]\nbloom=0\n[Color]\ncolor=0\n[WaterFX]\nwater=0\n[SceneFX]\ngrass=%d\ngrass_style=%d\ngrass_quality=2\ngrass_distance=12\ngrass_wind=0\n",int(grass),style);
        const int plants=understory?fputs("understory_grass=1\nunderstory_bush=1\nunderstory_flowers=1\n",file):0;
        return fclose(file)==0&&written>0&&plants>=0;
    };
    if(proxy){
        const auto dll=std::filesystem::absolute(proxy);
        proxyConfig=(dll.parent_path()/L"FENB.ini").wstring();
        CHECK(writeProxyConfig(true,0));
        const auto module=LoadLibraryW(dll.c_str());CHECK(module);
        using Create=IDirect3D9*(WINAPI *)(UINT);auto create=reinterpret_cast<Create>(GetProcAddress(module,"Direct3DCreate9"));CHECK(create);root.p=create(D3D_SDK_VERSION);
    }else root.p=Direct3DCreate9(D3D_SDK_VERSION);
    CHECK(root.p);
    D3DPRESENT_PARAMETERS pp{};pp.Windowed=TRUE;pp.SwapEffect=D3DSWAPEFFECT_DISCARD;pp.hDeviceWindow=window;
    pp.BackBufferWidth=Width;pp.BackBufferHeight=Height;pp.BackBufferFormat=D3DFMT_X8R8G8B8;pp.EnableAutoDepthStencil=TRUE;pp.AutoDepthStencilFormat=D3DFMT_D24X8;
    if(msaa){pp.MultiSampleType=D3DMULTISAMPLE_8_SAMPLES;CHECK(SUCCEEDED(root->CheckDeviceMultiSampleType(0,D3DDEVTYPE_HAL,pp.BackBufferFormat,TRUE,pp.MultiSampleType,nullptr)));}
    Com<IDirect3DDevice9> d;CHECK(SUCCEEDED(root->CreateDevice(0,D3DDEVTYPE_HAL,window,mixed?D3DCREATE_MIXED_VERTEXPROCESSING:D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,d.out())));
    if(mixed)CHECK(SUCCEEDED(d->SetSoftwareVertexProcessing(TRUE)));
    std::wstring clientModelPath;
    if(understoryOnly)clientModelPath=std::filesystem::path(assets).wstring()+L"\\";
    GrassFX grass(d,clientModelPath);CHECK(grass.supported());
    if(!proxy){Com<IDirect3DVertexBuffer9> source;constexpr unsigned count=grass_bounds::Block*3;
        CHECK(SUCCEEDED(d->CreateVertexBuffer(count*sizeof(Vertex),D3DUSAGE_WRITEONLY,0,D3DPOOL_MANAGED,source.out(),nullptr)));
        void *upload=nullptr;CHECK(SUCCEEDED(source->Lock(0,0,&upload,0)));
        for(unsigned i=0;i<count;++i){Vertex v{};v.x=float(i/grass_bounds::Block)*100;v.z=0;memcpy(static_cast<BYTE *>(upload)+i*sizeof(Vertex),&v,sizeof(v));}
        grass_bounds::Write write;write.begin(source,0,0,upload,0,true);write.finish(source);CHECK(SUCCEEDED(source->Unlock()));
        const float map[]={0,0,42};const auto world=Identity();
        CHECK(!grass_bounds::outside(source,0,40,0,81,world,map));
        CHECK(grass_bounds::outside(source,0,40,81,81,world,map));
        CHECK(!grass_bounds::outside(source,0,40,-1,81,world,map));
        auto translated=world;translated._41=-100;CHECK(!grass_bounds::outside(source,0,40,81,81,translated,map));
        // Partial writes invalidate their overlapping block; no stale early cull.
        CHECK(SUCCEEDED(source->Lock(81*40,40,&upload,0)));write.begin(source,81*40,40,upload,0,true);write.finish(source);source->Unlock();
        CHECK(!grass_bounds::outside(source,0,40,81,81,world,map));
        CHECK(grass_bounds::outside(source,0,40,162,81,world,map));
        CHECK(SUCCEEDED(source->Lock(0,0,&upload,0)));write.begin(source,0,0,upload,0,false);write.finish(source);source->Unlock();
        CHECK(!grass_bounds::outside(source,0,40,162,81,world,map));
        // Re-enable terrain tracking, then switch to engine-only tracking.
        CHECK(SUCCEEDED(source->Lock(0,0,&upload,0)));
        for (unsigned i=0;i<count;++i) {
            Vertex v{};
            v.x=100;
            memcpy(static_cast<BYTE *>(upload)+i*sizeof(Vertex),&v,sizeof(v));
        }
        write.begin(source,0,0,upload,0,true);
        write.finish(source);
        CHECK(SUCCEEDED(source->Unlock()));
        CHECK(grass_bounds::outside(source,0,40,0,81,world,map));
        CHECK(SUCCEEDED(source->Lock(0,0,&upload,0)));
        std::memset(upload,0,count*sizeof(Vertex));
        write.begin(source,0,0,upload,0,true,true);
        write.finish(source);
        CHECK(SUCCEEDED(source->Unlock()));
        CHECK(!grass_bounds::outside(source,0,40,0,81,world,map));
        Com<IDirect3DVertexBuffer9> prop;
        CHECK(SUCCEEDED(d->CreateVertexBuffer(7*32,D3DUSAGE_WRITEONLY,0x112,D3DPOOL_MANAGED,prop.out(),nullptr)));
        CHECK(SUCCEEDED(prop->Lock(0,0,&upload,0)));
        std::memset(upload,0,7*32);
        for(unsigned i=0;i<7;++i)static_cast<float*>(upload)[i*8]=100;
        grass_bounds::Write rigid;rigid.begin(prop,0,0,upload,0,true,true);rigid.finish(prop);prop->Unlock();
        CHECK(grass_bounds::outside(prop,0,32,0,7,world,map));
        CHECK(!grass_bounds::outside(prop,0,32,0,8,world,map));
        CHECK(!grass_bounds::outside(prop,0,32,0,7,translated,map));
        CHECK(!grass_bounds::outside(prop,0,40,0,7,world,map));
        CHECK(SUCCEEDED(prop->Lock(0,32,&upload,0)));rigid.begin(prop,0,32,upload,0,true);
        rigid.finish(prop);prop->Unlock();CHECK(!grass_bounds::outside(prop,0,32,0,7,world,map));}
    {
        GrassFX trail(d);float feet[]={0,0,0};
        Settings summer;summer.grass=summer.flarisSummer=true;
        trail.beginFrame(true,feet,1,true);GrassFXFixture::winter(trail,true);
        trail.capture(summer,[]{return D3D_OK;});CHECK(!GrassFXFixture::winter(trail));
        trail.beginFrame(true,feet,2,false);GrassFXFixture::winter(trail,true);
        trail.capture(summer,[]{return D3D_OK;});CHECK(GrassFXFixture::winter(trail));
        trail.beginFrame(true,feet,1,true);GrassFXFixture::updateImprints(trail,1000);
        CHECK(GrassFXFixture::imprintCount(trail)==1);
        feet[0]=.5f;trail.beginFrame(true,feet,1,true);GrassFXFixture::updateImprints(trail,1016);
        CHECK(GrassFXFixture::imprintCount(trail)==1&&GrassFXFixture::imprint(trail,0)[0]==.5f);
        for(int i=1;i<20;++i){feet[0]=float(i);trail.beginFrame(true,feet,1,true);GrassFXFixture::updateImprints(trail,1016+i*16);}
        CHECK(GrassFXFixture::imprintCount(trail)==20);
        GrassFXFixture::updateImprints(trail,10000);CHECK(GrassFXFixture::imprintCount(trail)==20);
        GrassFXFixture::updateImprints(trail,11320);CHECK(GrassFXFixture::imprintCount(trail)==1);
        feet[0]+=30;trail.beginFrame(true,feet,1,true);GrassFXFixture::updateImprints(trail,11336);
        CHECK(GrassFXFixture::imprintCount(trail)==1);
        trail.beginFrame(true,feet,2,true);CHECK(!GrassFXFixture::imprintCount(trail));
        trail.beginFrame(true,nullptr,1,true);GrassFXFixture::updateImprints(trail,11352);
        CHECK(!GrassFXFixture::imprintCount(trail));
    }
    {
        GrassFX trail(d);float feet[]={0,0,0};
        trail.beginFrame(true,feet,1,true);GrassFXFixture::updateImprints(trail,1000);
        for(unsigned step=1;step<=90;++step) {
            feet[0]=step*.5f;trail.beginFrame(true,feet,1,true);
            GrassFXFixture::updateImprints(trail,1000+step*100);
        }
        CHECK(GrassFXFixture::imprintCount(trail)>40);
        CHECK(GrassFXFixture::imprint(trail,GrassFXFixture::imprintCount(trail)-1)[0]<2);
        GrassFXFixture::updateImprints(trail,20000);CHECK(GrassFXFixture::imprintCount(trail)==1);
    }
    Com<IDirect3DTexture9> art,terrainCloud,nativeTallGrass;
    if(assets){
        auto module=LoadLibraryExW(L"d3dx9_43.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        using Load=HRESULT(WINAPI *)(IDirect3DDevice9 *,LPCWSTR,UINT,UINT,UINT,DWORD,D3DFORMAT,D3DPOOL,DWORD,DWORD,D3DCOLOR,void *,PALETTEENTRY *,IDirect3DTexture9 **);
        auto load=reinterpret_cast<Load>(GetProcAddress(module,"D3DXCreateTextureFromFileExW"));CHECK(load);
        for(const char *name:{"flaris_winter_grass.dds","flaris_winter_cobble.dds","flaris_winter_pavers.dds"}) {
            const std::string file=std::string(assets)+"/World/Texture/"+name;
            const std::wstring wide(file.begin(),file.end());
            for(auto format:{D3DFMT_UNKNOWN,D3DFMT_A8R8G8B8}) {
                Com<IDirect3DTexture9> seasonal;
                CHECK(SUCCEEDED(load(d,wide.c_str(),UINT(-1),UINT(-1),1,0,format,D3DPOOL_MANAGED,1,1,0,nullptr,nullptr,seasonal.out())));
                CHECK(GrassFXFixture::kind(grass,seasonal)==(!strcmp(name,"flaris_winter_grass.dds")?4u:6u));
            }
        }
        const auto tall=std::filesystem::path(assets)/"Model/Texture/Obj_UpresiaGrass01.dds";
        for(auto format:{D3DFMT_UNKNOWN,D3DFMT_A8R8G8B8}){
            CHECK(SUCCEEDED(load(d,tall.c_str(),UINT(-1),UINT(-1),0,0,format,D3DPOOL_MANAGED,1,1,0,nullptr,nullptr,nativeTallGrass.out())));
            CHECK(GrassFXFixture::kind(grass,nativeTallGrass)==5);
        }
        for(const char *name:{"ground_clay001.dds","ground_clay003.dds","ground_clay006.dds","ground_clay007.dds",
                              "ground_n_clay_lawn001.dds","Upresia_Ground01.dds","Upresia_Ground01_01.dds",
                              "rustia_lawn01.dds","ground_n_ice02.dds","ground_n_ice03.dds"}){
            const std::string file=std::string(assets)+"/World/Texture/"+name;const std::wstring native(file.begin(),file.end());
            for(auto format:{D3DFMT_UNKNOWN,D3DFMT_A8R8G8B8}){Com<IDirect3DTexture9> source;
                CHECK(SUCCEEDED(load(d,native.c_str(),UINT(-1),UINT(-1),0,0,format,D3DPOOL_MANAGED,1,1,0,nullptr,nullptr,source.out())));
                CHECK(GrassFXFixture::kind(grass,source)==(!strcmp(name,"rustia_lawn01.dds")?1u:strstr(name,"ice")?4u:3u));}
        }
        for(const char *name:{"brick_MaFl01_new.dds","5da3e18d.tga","Obj_FLGR01.dds"})for(auto format:{D3DFMT_UNKNOWN,D3DFMT_A8R8G8B8}){
            const std::string file=std::string(assets)+"/World/Texture/"+name;
            const std::wstring native(file.begin(),file.end());Com<IDirect3DTexture9> brick;
            CHECK(SUCCEEDED(load(d,native.c_str(),UINT(-1),UINT(-1),0,0,format,D3DPOOL_MANAGED,1,1,0,nullptr,nullptr,brick.out())));
            CHECK(GrassFXFixture::kind(grass,brick)==6);
        }
        for(const char *name:{"ground_clay002.dds","ground_clay004.dds","ground_clay005.dds","ground_clay009.dds",
                              "rock-brown01.dds","rock_FlGray01.dds","Cisland_sand.dds"})
            for(auto format:{D3DFMT_UNKNOWN,D3DFMT_A8R8G8B8}){
                const auto file=std::filesystem::path(assets)/"World/Texture"/name;
                Com<IDirect3DTexture9> soil;
                CHECK(SUCCEEDED(load(d,file.c_str(),UINT(-1),UINT(-1),1,0,format,D3DPOOL_MANAGED,1,1,0,nullptr,nullptr,soil.out())));
                CHECK(GrassFXFixture::kind(grass,soil)==9);
            }
        for(const char *name:{"sky_cloud01.dds","sky_cloud02.dds"})for(auto format:{D3DFMT_UNKNOWN,D3DFMT_A8R8G8B8}){
            const std::string file=std::string(assets)+"/World/Texture/"+name;
            const std::wstring native(file.begin(),file.end());Com<IDirect3DTexture9> cloud;
            CHECK(SUCCEEDED(load(d,native.c_str(),UINT(-1),UINT(-1),0,0,format,D3DPOOL_MANAGED,1,1,0,nullptr,nullptr,cloud.out())));
            CHECK(GrassFXFixture::kind(grass,cloud)==8);
            if(!terrainCloud.p)std::swap(terrainCloud.p,cloud.p);
        }
        std::string path=std::string(assets)+"/World/Texture/ground_lawn001.dds";std::wstring wide(path.begin(),path.end());
        CHECK(SUCCEEDED(load(d,wide.c_str(),UINT(-1),UINT(-1),0,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,1,1,0,nullptr,nullptr,art.out())));
    }else{
        CHECK(SUCCEEDED(d->CreateTexture(32,32,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,art.out(),nullptr)));
        D3DLOCKED_RECT lock{};art->LockRect(0,&lock,nullptr,0);
        for(UINT y=0;y<32;++y)for(UINT x=0;x<32;++x)((DWORD *)((BYTE *)lock.pBits+y*lock.Pitch))[x]=D3DCOLOR_ARGB(255,75+(x*17+y*13)%20,100+(x*19+y*23)%25,24);
        art->UnlockRect(0);DWORD kind=1;art->SetPrivateData(GrassTag,&kind,4,0);
    }
    std::vector<Vertex> vertices;std::vector<WORD> indices;
    constexpr int Grid=48;
    for(int z=0;z<=Grid;++z)for(int x=0;x<=Grid;++x){float wx=-30+x*60.f/Grid,wz=-12+z*70.f/Grid;
        float nx=-.45f*.19f*std::cos(wx*.19f),nz=.25f*.23f*std::sin(wz*.23f),length=std::sqrt(nx*nx+nz*nz+1);
        vertices.push_back({wx,Ground(wx,wz),wz,nx/length,1/length,nz/length,wx*.18f,wz*.18f,0,0});}
    for(int z=0;z<Grid;++z)for(int x=0;x<Grid;++x){WORD a=WORD(z*(Grid+1)+x),b=a+Grid+1;indices.insert(indices.end(),{a,b,WORD(a+1),WORD(a+1),b,WORD(b+1)});}
    Com<IDirect3DVertexBuffer9> vb;Com<IDirect3DIndexBuffer9> ib;
    const DWORD usage=D3DUSAGE_WRITEONLY|(mixed?D3DUSAGE_SOFTWAREPROCESSING:0);
    CHECK(SUCCEEDED(d->CreateVertexBuffer(UINT(vertices.size()*sizeof(Vertex)),usage,0,D3DPOOL_MANAGED,vb.out(),nullptr)));
    CHECK(SUCCEEDED(d->CreateIndexBuffer(UINT(indices.size()*2),usage,D3DFMT_INDEX16,D3DPOOL_MANAGED,ib.out(),nullptr)));
    void *data=nullptr;vb->Lock(0,0,&data,0);memcpy(data,vertices.data(),vertices.size()*sizeof(Vertex));vb->Unlock();
    ib->Lock(0,0,&data,0);memcpy(data,indices.data(),indices.size()*2);ib->Unlock();
    Com<IDirect3DVertexBuffer9> distantVB;
    CHECK(SUCCEEDED(d->CreateVertexBuffer(81*sizeof(Vertex),usage,0,D3DPOOL_MANAGED,distantVB.out(),nullptr)));
    CHECK(SUCCEEDED(distantVB->Lock(0,0,&data,0)));
    for(unsigned v=0;v<81;++v){auto vertex=vertices[v];vertex.x+=2000;memcpy(static_cast<BYTE *>(data)+v*sizeof(Vertex),&vertex,sizeof(vertex));}
    grass_bounds::Write boundsWrite;boundsWrite.begin(distantVB,0,0,data,0,true);boundsWrite.finish(distantVB);CHECK(SUCCEEDED(distantVB->Unlock()));
    const auto identity=Identity();auto view=identity;
    float cameraEye[]={0,2.3f,-5};float player[]={0,0,8};bool followPlayer=false;uint64_t worldKey=0;
    auto camera=[&](float pitch,float yaw){
        view=identity;const float c=std::cos(pitch),s=std::sin(pitch),cy=std::cos(yaw),sy=std::sin(yaw);
        view._11=cy;view._12=sy*s;view._13=sy*c;
        view._21=0;view._22=c;view._23=-s;
        view._31=-sy;view._32=cy*s;view._33=cy*c;
        for(int axis=0;axis<3;++axis)
            view.m[3][axis]=-(cameraEye[0]*view.m[0][axis]+cameraEye[1]*view.m[1][axis]+cameraEye[2]*view.m[2][axis]);
    };
    camera(.16f,0);
    auto projection=identity;projection._11=1.2f;projection._22=1.2f*Width/Height;projection._33=200/199.9f;projection._34=1;projection._43=-.1f*projection._33;projection._44=0;
    Settings settings;settings.grass=true;settings.grassQuality=2;settings.grassWind=0;
    bool road=false,roadGradient=false,roadProp=false,rebasedRoad=false;DWORD roadAlpha=255,terrainFVF=0x212;unsigned stateErrors=0,extraDraws=0;
    bool groundTest=false,roadTest=false,sourceSRGB=false,roadWrite=true,leafProp=false,propBlend=false,doubleProp=false,nativeLeaf=false;float propHeight=0;int lightingCase=0;
    float directionalAmbient=0;
    bool distantTiles=false;size_t pendingAfterTiles=0;
    bool translucentLeaf=false,earlyGrass=true,refinementBoundary=false,grassBeforeMist=false;
    int translucentEffect=0;
    bool coverBeforeEffect=false;
    bool paving=false,pavingUnderlay=false,maskOnly=false;
    int slopeLayers=0;
    bool waterMask=false;
    DWORD maskMip=0;
    float waterY=0;
    Com<IDirect3DTexture9> dirt,coverage;
    CHECK(SUCCEEDED(d->CreateTexture(8,8,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,dirt.out(),nullptr)));
    CHECK(SUCCEEDED(d->CreateTexture(8,8,0,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,coverage.out(),nullptr)));
    // Deliberately different lower mips expose camera-selected mask sampling.
    for(UINT level=1;level<coverage->GetLevelCount();++level){
        D3DLOCKED_RECT lock{};CHECK(SUCCEEDED(coverage->LockRect(level,&lock,nullptr,0)));
        const UINT size=8u>>level;
        for(UINT y=0;y<size;++y)for(UINT x=0;x<size;++x)
            reinterpret_cast<DWORD *>(static_cast<BYTE *>(lock.pBits)+y*lock.Pitch)[x]=0x00ffffff;
        CHECK(SUCCEEDED(coverage->UnlockRect(level)));
    }
    {D3DLOCKED_RECT lock{};dirt->LockRect(0,&lock,nullptr,0);for(int y=0;y<8;++y)for(int x=0;x<8;++x)((DWORD *)((BYTE *)lock.pBits+y*lock.Pitch))[x]=0xff826a40;dirt->UnlockRect(0);}
    Com<IDirect3DTexture9> nativeCard,nativePlant;
    if(proxy){
        auto makeCard=[&](Com<IDirect3DTexture9> &texture,DWORD color,DWORD kind){
            D3DLOCKED_RECT lock{};
            if(FAILED(d->CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,texture.out(),nullptr))||
               FAILED(texture->LockRect(0,&lock,nullptr,0)))return false;
            *static_cast<DWORD *>(lock.pBits)=color;
            return SUCCEEDED(texture->UnlockRect(0))&&SUCCEEDED(texture->SetPrivateData(GrassTag,&kind,sizeof(kind),0));
        };
        CHECK(makeCard(nativeCard,0xffff00ff,2)&&makeCard(nativePlant,0xff00ffff,5));
    }
    bool flaris=false;
    DWORD skyColor=0xff9aaeb7;
    auto render=[&](bool on){
        StateGuard outer(d);grass.beginFrame(on,followPlayer?player:nullptr,worldKey,flaris);
        d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,skyColor,1,0);
        d->SetTransform(D3DTS_WORLD,&identity);d->SetTransform(D3DTS_VIEW,&view);d->SetTransform(D3DTS_PROJECTION,&projection);
        d->SetVertexShader(nullptr);d->SetPixelShader(nullptr);d->SetFVF(terrainFVF);
        d->SetRenderState(D3DRS_ZENABLE,TRUE);d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);d->SetRenderState(D3DRS_ZFUNC,D3DCMP_LESSEQUAL);
        d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);d->SetRenderState(D3DRS_ALPHATESTENABLE,groundTest);d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
        d->SetRenderState(D3DRS_LIGHTING,TRUE);d->SetRenderState(D3DRS_AMBIENT,lightingCase==1?0xff503458:lightingCase==2?0xff080810:0xff60605a);
        D3DMATERIAL9 material{};material.Diffuse={1,1,1,1};material.Ambient={1,1,1,1};d->SetMaterial(&material);
        D3DLIGHT9 light{};light.Type=D3DLIGHT_DIRECTIONAL;light.Direction={.3f,-.86f,.4f};light.Diffuse={.65f,.65f,.55f,1};
        light.Ambient={directionalAmbient,directionalAmbient,directionalAmbient,1};
        d->SetLight(0,&light);d->LightEnable(0,TRUE);
        if(lightingCase){light.Diffuse=lightingCase==1?D3DCOLORVALUE{.7f,.4f,.8f,1}:D3DCOLORVALUE{.02f,.025f,.05f,1};d->SetLight(0,&light);}
        d->SetRenderState(D3DRS_FOGENABLE,FALSE);
        d->SetTexture(0,art);d->SetTexture(1,nullptr);
        d->SetSamplerState(0,D3DSAMP_SRGBTEXTURE,sourceSRGB);
        d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_MODULATE);d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);d->SetTextureStageState(0,D3DTSS_COLORARG2,D3DTA_DIFFUSE);
        d->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE);d->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_DISABLE);
        for(DWORD stage=0;stage<2;++stage){d->SetTextureStageState(stage,D3DTSS_TEXCOORDINDEX,stage);d->SetTextureStageState(stage,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_DISABLE);
            d->SetSamplerState(stage,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);d->SetSamplerState(stage,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);d->SetSamplerState(stage,D3DSAMP_MIPFILTER,D3DTEXF_LINEAR);}
        d->SetStreamSource(0,vb,0,sizeof(Vertex));d->SetIndices(ib);
        d->BeginScene();const SurfaceDraw geometry{D3DPT_TRIANGLELIST,0,UINT(indices.size()/3),0,UINT(vertices.size()),0,true};
        auto draw=[&](){return d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,UINT(vertices.size()),0,UINT(indices.size()/3));};
        if(on&&!proxy&&pavingUnderlay){
            StateGuard roadState(d);
            D3DLOCKED_RECT lock{};coverage->LockRect(0,&lock,nullptr,0);
            for(int y=0;y<8;++y)for(int x=0;x<8;++x)((DWORD *)((BYTE *)lock.pBits+y*lock.Pitch))[x]=x<4?0:0xffffffff;
            coverage->UnlockRect(0);
            const DWORD tag=6;dirt->SetPrivateData(GrassTag,&tag,sizeof(tag),0);
            d->SetTexture(0,dirt);d->SetTexture(1,coverage);
            d->SetSamplerState(1,D3DSAMP_MAXMIPLEVEL,maskMip);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
            d->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);d->SetTextureStageState(1,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
            const Vertex strip[]={{-3,0,4,0,1,0,0,0,.125f,.5f},{3,0,4,0,1,0,1,0,.875f,.5f},
                                  {-3,0,12,0,1,0,0,1,.125f,.5f},{3,0,12,0,1,0,1,1,.875f,.5f}};
            grass.capture(settings,[&](){return d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,strip,sizeof(Vertex));});
        }
        if(on&&!proxy){
            if(slopeLayers){
                if(slopeLayers==2){
                    const DWORD soilKind=3;
                    dirt->SetPrivateData(GrassTag,&soilKind,sizeof(soilKind),0);
                    d->SetTexture(0,dirt);
                    grass.capture(settings,draw,geometry);
                    d->SetTexture(0,art);
                }
                // A partially blended lawn can be the first accepted layer
                // at this point, even when native terrain already exists.
                material.Diffuse.a=.5f;d->SetMaterial(&material);
                d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
                d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
                d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
                grass.capture(settings,draw,geometry);
                material.Diffuse.a=1;d->SetMaterial(&material);
                d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
            }else grass.capture(settings,draw,geometry);
        }
        draw();
        if(on&&!proxy&&extraDraws){
            // A shallow view of the native client contains more than 2,048 terrain
            // passes. Replay small buffered tiles without changing the receiver.
            auto tile=geometry;tile.primitives=2;
            if(distantTiles){d->SetStreamSource(0,distantVB,0,sizeof(Vertex));tile.vertices=81;}
            for(unsigned pass=0;pass<extraDraws;++pass)grass.capture(settings,draw,tile);
            pendingAfterTiles=GrassFXFixture::queued(grass);
        }
        if(road){
            D3DLOCKED_RECT lock{};coverage->LockRect(0,&lock,nullptr,0);
            for(int y=0;y<8;++y)for(int x=0;x<8;++x)((DWORD *)((BYTE *)lock.pBits+y*lock.Pitch))[x]=D3DCOLOR_ARGB(roadGradient?x*255/7:roadAlpha,255,255,255);coverage->UnlockRect(0);
            std::vector<Vertex> strip;
            for(int segment=0;segment<48;++segment){float a=-12+segment*70.f/48,b=a+70.f/48;
                for(auto p:{std::pair{-1.5f,a},std::pair{-1.5f,b},std::pair{1.5f,a},std::pair{1.5f,a},std::pair{-1.5f,b},std::pair{1.5f,b}})
                    strip.push_back({p.first,Ground(p.first,p.second)+.005f+propHeight,p.second,0,1,0,p.first,p.second,roadGradient?(p.first+1.5f)/3:.5f,.5f});}
            d->SetRenderState(D3DRS_ZWRITEENABLE,roadWrite);
            d->SetRenderState(D3DRS_ALPHATESTENABLE,roadTest);
            if(!nativeLeaf){DWORD tag=leafProp?5u:paving?6u:0u;dirt->SetPrivateData(GrassTag,&tag,4,0);}
            d->SetTexture(0,dirt);d->SetTexture(1,coverage);
            d->SetSamplerState(1,D3DSAMP_MAXMIPLEVEL,maskMip);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
            d->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_SELECTARG1);d->SetTextureStageState(1,D3DTSS_COLORARG1,D3DTA_CURRENT);
            d->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);d->SetTextureStageState(1,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
            if(roadProp){d->SetFVF(0x112);d->SetRenderState(D3DRS_ALPHABLENDENABLE,propBlend);d->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE);}
            auto drawRoad=[&](){return d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,UINT(strip.size()/3),strip.data(),sizeof(Vertex));};
            if(on&&!proxy){
                if(rebasedRoad){
                    auto localView=view,localWorld=identity;
                    localWorld._41=256;
                    for(int i=0;i<3;++i)localView.m[3][i]-=256*view.m[0][i];
                    d->SetTransform(D3DTS_VIEW,&localView);d->SetTransform(D3DTS_WORLD,&localWorld);
                    d->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_MODULATE);
                    d->SetTextureStageState(1,D3DTSS_ALPHAARG2,D3DTA_CURRENT);
                }
                grass.capture(settings,drawRoad);
                if(rebasedRoad){
                    d->SetTransform(D3DTS_VIEW,&view);d->SetTransform(D3DTS_WORLD,&identity);
                }
                grass.beforeTranslucency(settings);
            }
            if(!maskOnly)drawRoad();
            if(doubleProp){
                auto shifted=identity;shifted._42=paving?-2.f:5.f;
                d->SetTransform(D3DTS_WORLD,&shifted);
                if(paving){DWORD lowerProp=0;dirt->SetPrivateData(GrassTag,&lowerProp,4,0);}
                if(on&&!proxy)grass.capture(settings,drawRoad);
                drawRoad();d->SetTransform(D3DTS_WORLD,&identity);
            }
        }
        if(refinementBoundary&&on&&!proxy)grassBeforeMist=grass.drawBeforeEffect(settings);
        if(waterMask){
            struct WaterVertex {float x,y,z,nx,ny,nz;DWORD color;float u,v;};
            const WaterVertex strip[]={{-3,waterY,0,0,1,0,0,0,0},{3,waterY,0,0,1,0,0,1,0},
                                      {-3,waterY,24,0,1,0,0,0,1},{3,waterY,24,0,1,0,0,1,1}};
            d->SetFVF(0x152);
            d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
            d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
            auto drawWater=[&](){return d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,strip,sizeof(WaterVertex));};
            if(on&&!proxy)grass.capture(settings,drawWater,{},true);
        }
        if(translucentLeaf||translucentEffect){
            d->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
            d->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);d->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
            d->SetFVF(0x102);
            const DWORD leafTag=5;dirt->SetPrivateData(GrassTag,&leafTag,4,0);d->SetTexture(0,dirt);
            if(translucentEffect){
                const DWORD unknown=0;dirt->SetPrivateData(GrassTag,&unknown,4,0);
                d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
                d->SetRenderState(D3DRS_DESTBLEND,translucentEffect==2?D3DBLEND_ONE:D3DBLEND_INVSRCALPHA);
            }
            if(on&&!proxy&&earlyGrass)grass.beforeTranslucency(settings);
            if(translucentEffect&&on&&!proxy&&earlyGrass){
                coverBeforeEffect=GrassFXFixture::drifts(grass);
                DWORD restored=TRUE;d->GetRenderState(D3DRS_ZWRITEENABLE,&restored);stateErrors+=restored!=FALSE;
                d->GetRenderState(D3DRS_DESTBLEND,&restored);
                stateErrors+=restored!=DWORD(translucentEffect==2?D3DBLEND_ONE:D3DBLEND_INVSRCALPHA);
                Com<IDirect3DBaseTexture9> savedArt;d->GetTexture(0,savedArt.out());stateErrors+=savedArt.p!=dirt.p;
            }
            // Native proximity-faded leaves can still write depth. Their color
            // must blend over grass that has already been submitted.
            struct Leaf {float x,y,z,w;DWORD color;};
            const Leaf leaf[]={{-.5f,-.5f,.01f,1,0x40406020},{Width-.5f,-.5f,.01f,1,0x40406020},
                               {-.5f,Height-.5f,.01f,1,0x40406020},{Width-.5f,Height-.5f,.01f,1,0x40406020}};
            d->SetVertexShader(nullptr);d->SetPixelShader(nullptr);d->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE);
            d->SetTexture(0,nullptr);d->SetRenderState(D3DRS_LIGHTING,FALSE);d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
            d->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);
            d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
            d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE);
            d->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE);
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,leaf,sizeof(Leaf));
        }
        if(on&&!proxy){
            // Native software vertex processing has no vertex texture fetch.
            // Probe binding restoration only in the hardware host mode.
            if(!mixed)d->SetTexture(D3DVERTEXTEXTURESAMPLER1,art);
            if(settings.grassStyle==1){d->SetTexture(2,art);d->SetTexture(3,dirt);}
            if(understoryOnly){
                d->SetTexture(6,dirt);d->SetSamplerState(6,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
                if(settings.grass){
                    Com<IDirect3DBaseTexture9> previous;
                    d->GetTexture(0,previous.out());d->SetTexture(0,nativeTallGrass);
                    stateErrors+=grass.replacesNativeCard(settings);
                    d->SetTexture(0,previous);
                }
            }
            if(!mixed){d->SetStreamSourceFreq(0,D3DSTREAMSOURCE_INDEXEDDATA|3);d->SetStreamSourceFreq(1,D3DSTREAMSOURCE_INSTANCEDATA|1);}
            grass.draw(settings);
            Com<IDirect3DBaseTexture9> restored;d->GetTexture(D3DVERTEXTEXTURESAMPLER1,restored.out());
            stateErrors+=restored.p!=(mixed?nullptr:art.p);
            if(settings.grassStyle==1){d->GetTexture(2,restored.out());stateErrors+=restored.p!=art.p;d->GetTexture(3,restored.out());stateErrors+=restored.p!=dirt.p;}
            if(understoryOnly){
                DWORD address=0;
                d->GetTexture(6,restored.out());d->GetSamplerState(6,D3DSAMP_ADDRESSU,&address);
                stateErrors+=restored.p!=dirt.p||address!=D3DTADDRESS_CLAMP;
            }
            stateErrors+=d->GetSoftwareVertexProcessing()!=BOOL(mixed);
            UINT a=0,b=0;d->GetStreamSourceFreq(0,&a);d->GetStreamSourceFreq(1,&b);
            stateErrors+=a!=(mixed?1u:D3DSTREAMSOURCE_INDEXEDDATA|3)||b!=(mixed?1u:D3DSTREAMSOURCE_INSTANCEDATA|1);
            d->SetStreamSourceFreq(0,1);d->SetStreamSourceFreq(1,1);
        }
        if(proxy){
            // The near field is eligible for generated grass. This stock patch
            // at z=23 is beyond the 12-unit radius from the camera at z=-5.
            struct CardVertex {float x,y,z,nx,ny,nz,u,v;};
            d->SetFVF(D3DFVF_XYZ|D3DFVF_NORMAL|D3DFVF_TEX1);
            d->SetRenderState(D3DRS_LIGHTING,FALSE);
            d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
            d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
            auto drawCard=[&](float x,IDirect3DTexture9 *texture){
                const CardVertex card[]={{x,.1f,23,0,0,-1,0,1},{x+2,.1f,23,0,0,-1,1,1},
                    {x,1.5f,23,0,0,-1,0,0},{x+2,1.5f,23,0,0,-1,1,0}};
                const WORD indices[]={0,1,2,3};
                d->SetTexture(0,texture);
                return d->DrawIndexedPrimitiveUP(D3DPT_TRIANGLESTRIP,0,4,2,indices,D3DFMT_INDEX16,card,sizeof(CardVertex));
            };
            if(FAILED(drawCard(-2.5f,nativeCard)))return std::vector<DWORD>{};
            Com<IDirect3DVertexBuffer9> stream;Com<IDirect3DIndexBuffer9> index;
            UINT offset=0,stride=0;
            if(FAILED(d->GetStreamSource(0,stream.out(),&offset,&stride))||FAILED(d->GetIndices(index.out()))||
               stream.p||index.p||FAILED(drawCard(.5f,nativePlant)))return std::vector<DWORD>{};
            struct Hud {float x,y,z,w;DWORD color;};const Hud marker[]={{8,8,0,1,0xffdc2020},{64,8,0,1,0xffdc2020},{8,30,0,1,0xffdc2020},{64,30,0,1,0xffdc2020}};
            d->SetVertexShader(nullptr);d->SetPixelShader(nullptr);d->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE);d->SetRenderState(D3DRS_ZENABLE,FALSE);d->SetRenderState(D3DRS_LIGHTING,FALSE);
            d->SetTexture(0,nullptr);d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,marker,sizeof(Hud));
        }
        d->EndScene();return Read(d);
    };
    if(understoryOnly&&proxy){
        std::vector<DWORD> bare;
        for(bool show:{false,true}){
            CHECK(writeProxyConfig(false,0,show));
            CHECK(SUCCEEDED(d->Present(nullptr,nullptr,nullptr,nullptr)));
            Sleep(600);
            CHECK(SUCCEEDED(d->Present(nullptr,nullptr,nullptr,nullptr)));
            const auto image=render(true);
            CHECK(image.size()==Width*Height&&(image[15*Width+15]&0xffffff)==0xdc2020);
            CHECK(std::count_if(image.begin(),image.end(),[](DWORD p){return (p&0xffffff)==0xff00ff;})>100);
            if(show){
                size_t changed=0;
                for(size_t i=Width*32;i<image.size();++i)changed+=image[i]!=bare[i];
                CHECK(changed>1000&&Save(image,L"artifacts/understory/proxy-field.png"));
            }else bare=image;
        }
        puts("PASS: the runtime proxy adds native plants before the HUD with stock grasses preserved.");
        return 0;
    }
    if(understoryOnly){
        settings.grass=false;
        const auto bare=render(false);
        CHECK(bare.size()==Width*Height);
        auto difference=[&](const std::vector<DWORD> &image){
            size_t changed=0;
            for(size_t i=0;i<bare.size();++i){
                bool distinct=false;
                for(unsigned shift:{0u,8u,16u})
                    distinct|=std::abs(int((bare[i]>>shift)&255)-int((image[i]>>shift)&255))>(msaa?2:0);
                changed+=distinct;
            }
            return changed;
        };
        for(const auto &species:understory::SpeciesList){
            settings.*species.enabled=true;
            settings.*species.frequency=0;
            CHECK(Delta(render(true),bare)<=(msaa?2u:0u));
            settings.*species.frequency=50;
            const auto sparse=render(true);
            CHECK(GrassFXFixture::understory(grass)&&!grass.understoryUnavailable(settings)&&
                  GrassFXFixture::count(grass)==0&&sparse.size()==bare.size()&&difference(sparse)>100);
            settings.*species.frequency=300;
            const auto dense=render(true);
            CHECK(dense.size()==bare.size()&&difference(dense)>difference(sparse));
            settings.*species.enabled=false;
            settings.*species.frequency=100;
        }
        settings.understoryBushVarieties=true;
        CHECK(Delta(render(true),bare)<=(msaa?2u:0u)&&!GrassFXFixture::bushVarieties(grass));
        settings.understoryBush=true;
        const auto varieties=render(true);
        CHECK(GrassFXFixture::understory(grass)&&!grass.understoryUnavailable(settings)&&
              GrassFXFixture::bushVarieties(grass)==understory::BushTextureCount&&
              GrassFXFixture::berryTriangles(grass)==15*20);
        settings.understoryBushVarieties=false;
        const auto originals=render(true);
        CHECK(difference(varieties)>100&&difference(originals)>100&&Delta(varieties,originals)>16);
        CHECK(Save(varieties,L"artifacts/understory/bush-varieties.png"));

        settings.understoryGrass=settings.understoryFlowers=settings.understoryBushVarieties=true;
        // Azria also uses exposed, plantable soil textures on its paths.
        worldKey=(uint64_t{0x1234}<<32)|2;
        CHECK(Delta(render(true),bare)<=(msaa?2u:0u)&&!GrassFXFixture::understory(grass));
        settings.grass=true;
        const auto azriaWithGrass=render(true);
        CHECK(azriaWithGrass.size()==bare.size()&&difference(azriaWithGrass)>100&&
              GrassFXFixture::started(grass)&&!GrassFXFixture::understory(grass));
        worldKey=0;
        directionalAmbient=.20f;
        CHECK(render(true).size()==bare.size()&&GrassFXFixture::understory(grass)&&
              GrassFXFixture::count(grass)>0&&!stateErrors&&
              std::abs(GrassFXFixture::plantAmbient(grass)-(96.f/255.f+.20f))<.001f);
        settings.grass=false;
        const auto full=render(true);
        CHECK(GrassFXFixture::understory(grass)&&!stateErrors);
        CHECK(Save(bare,L"artifacts/understory/terrain.png")&&Save(full,L"artifacts/understory/100-percent.png"));
        camera(.38f,.38f);
        CHECK(Save(render(true),L"artifacts/understory/alternate-angle.png")&&GrassFXFixture::understory(grass));
        grass.invalidate();
        CHECK(!grass.bytes()&&!GrassFXFixture::bushVarieties(grass));
        CHECK(render(true).size()==bare.size()&&GrassFXFixture::understory(grass)&&
              GrassFXFixture::bushVarieties(grass)==understory::BushTextureCount);
        puts("PASS: Azria exclusion, tall and dense grass coexistence, native ambient, round red berries, density, state restoration and resource recreation.");
        return 0;
    }
    if(proxy){
        for(int mode:{0,1,2,3}){
            CHECK(writeProxyConfig(mode!=1,mode==2?1:0));
            const DWORD terrainKind=mode==3?0u:1u;
            CHECK(SUCCEEDED(art->SetPrivateData(GrassTag,&terrainKind,sizeof(terrainKind),0)));
            Sleep(575);
            CHECK(SUCCEEDED(d->Present(nullptr,nullptr,nullptr,nullptr)));
            for(float yaw:{-.2f,0.f,.2f}){
                camera(.16f,yaw);
                const auto result=render(true);CHECK(result.size()==Width*Height);
                CHECK((result[15*Width+15]&0xffffff)==0xdc2020);
                const auto countColor=[&](DWORD color){return std::count_if(result.begin(),result.end(),[=](DWORD p){return (p&0xffffff)==color;});};
                CHECK(countColor(0x00ffff)>100);
                CHECK(mode==0||mode==2?countColor(0xff00ff)==0:countColor(0xff00ff)>100);
                if(yaw==0&&mode==0)CHECK(Save(result,L"artifacts/grass/field-proxy.png"));
                if(yaw==0&&mode==1)CHECK(Save(result,L"artifacts/grass/field-proxy-off.png"));
                if(yaw==0&&mode==2)CHECK(Save(result,L"artifacts/grass/field-proxy-simple.png"));
                CHECK(SUCCEEDED(d->Present(nullptr,nullptr,nullptr,nullptr)));
            }
        }
        puts("PASS: both grass styles replace stock grass outside the radius, with native foliage, HUD and fallback preserved.");
        return 0;
    }
    auto off=render(false),on=render(true);
    refinementBoundary=true;
    const auto atRefinement=render(true);
    CHECK(grassBeforeMist&&atRefinement.size()==on.size()&&Delta(atRefinement,off)>20);
    refinementBoundary=false;
    printf("Grass started=%d failed=%d instances=%u bytes=%zu\n",GrassFXFixture::started(grass),GrassFXFixture::failed(grass),GrassFXFixture::count(grass),grass.bytes());
    CHECK(off.size()==Width*Height&&on.size()==off.size());CHECK(GrassFXFixture::started(grass)&&!GrassFXFixture::failed(grass));
    unsigned changed=0;for(size_t i=0;i<off.size();++i)changed+=off[i]!=on[i];printf("Changed pixels: %u\n",changed);CHECK(changed>10000);
    CreateDirectoryW(L"artifacts/grass",nullptr);CHECK(Save(off,L"artifacts/grass/field-off.png")&&Save(on,L"artifacts/grass/field-on.png"));
    const UINT detailedVertices=GrassFXFixture::bladeVertices(grass);CHECK(detailedVertices>0);
    settings.grassStyle=1;
    // Multi-leaf alpha strips must keep visible coverage as the camera rotates;
    // a field of similarly aligned carrier planes would disappear side-on.
    for(float pitch:{.03f,.35f,.9f,1.46f})for(float yaw:{-.6f,0.f,.6f}){
        camera(pitch,yaw);const auto bare=render(false),cards=render(true);
        unsigned visible=0;for(size_t px=0;px<bare.size();++px)visible+=bare[px]!=cards[px];
        const auto submitted=GrassFXFixture::visible(grass),total=GrassFXFixture::count(grass);
        CHECK(submitted>0 && (pitch>1.4f ? submitted==total : submitted<total));
        printf("Simple grass camera pitch=%.2f yaw=%.2f visible=%u\n",pitch,yaw,visible);
        CHECK(GrassFXFixture::started(grass)&&!GrassFXFixture::failed(grass)&&visible>1000);
    }
    camera(.16f,0);
    const auto simple=render(true);
    CHECK(GrassFXFixture::hasLeafArt(grass)&&GrassFXFixture::hasOriginalModel(grass)&&Delta(on,simple)>20);
    CHECK(Save(simple,L"artifacts/grass/field-simple.png"));
    const float savedSimpleVariation=settings.grassVariation;
    settings.grassVariation=0;
    const auto restrainedSimple=render(true);
    settings.grassVariation=1;
    const auto variedSimple=render(true);
    CHECK(Delta(restrainedSimple,variedSimple)>20&&!GrassFXFixture::failed(grass));
    settings.grassVariation=savedSimpleVariation;
    settings.grassGroundTint=true;
    const auto simpleTint=render(true);
    printf("Simple ground-tint no-op delta=%u\n",Delta(simple,simpleTint));
    CHECK(Delta(simple,simpleTint)<=(msaa?32u:0u));
    settings.grassGroundTint=false;
    followPlayer=true;cameraEye[1]=8;cameraEye[2]=7.3f;camera(1.48f,0);
    const auto aboveBare=render(false),aboveSimple=render(true);
    unsigned aboveChanged=0;
    for(size_t i=0;i<aboveSimple.size();++i)aboveChanged+=aboveSimple[i]!=aboveBare[i];
    CHECK(aboveSimple.size()==on.size()&&aboveChanged>10000&&GrassFXFixture::hasLeafArt(grass));
    followPlayer=false;cameraEye[1]=2.3f;cameraEye[2]=-5;camera(.16f,0);
    settings.grassStyle=0;
    CHECK(Delta(on,render(true))<=(msaa?32u:0u));
    {
        Com<IDirect3DTexture9> soil;
        CHECK(SUCCEEDED(d->CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,soil.out(),nullptr)));
        const DWORD kind=1;
        CHECK(SUCCEEDED(soil->SetPrivateData(GrassTag,&kind,sizeof(kind),0)));
        std::swap(art.p,soil.p);
        for(const DWORD pixel:{0xffa8783cu,0xff238f53u}){
            D3DLOCKED_RECT lock{};CHECK(SUCCEEDED(art->LockRect(0,&lock,nullptr,0)));
            *static_cast<DWORD *>(lock.pBits)=pixel;
            CHECK(SUCCEEDED(art->UnlockRect(0)));
            const auto bare=render(false),fixed=render(true);
            settings.grassGroundTint=true;
            const auto adapted=render(true);
            CHECK(adapted.size()==on.size()&&GrassFXFixture::started(grass)&&!GrassFXFixture::failed(grass));
            const bool warm=pixel==0xffa8783cu;
            auto warmth=[](DWORD color){return int((color>>16)&255)-int((color>>8)&255);};
            unsigned grassPixels=0;long shift=0;
            for(size_t i=0;i<adapted.size();++i){
                if(fixed[i]==bare[i]||adapted[i]==bare[i])continue;
                ++grassPixels;shift+=warmth(adapted[i])-warmth(fixed[i]);
            }
            const float mean=grassPixels?float(shift)/grassPixels:0;
            printf("Ground tint %s: %u pixels, mean red-green shift=%.2f\n",warm?"warm":"green",grassPixels,mean);
            CHECK(grassPixels>10000&&(warm?mean>9:mean<-5));
            CHECK(detailedVertices==GrassFXFixture::bladeVertices(grass));
            if(warm)CHECK(Save(fixed,L"artifacts/grass/ground-tint-off.png")&&Save(adapted,L"artifacts/grass/ground-tint-on.png"));
            else CHECK(Save(adapted,L"artifacts/grass/ground-tint-green.png"));
            settings.grassGroundTint=false;
        }
        std::swap(art.p,soil.p);
        CHECK(Delta(on,render(true))<=(msaa?32u:0u));
    }
    translucentLeaf=true;earlyGrass=false;const auto lateLeaf=render(true);
    earlyGrass=true;const auto overGrass=render(true);translucentLeaf=false;
    double blendError=0;
    for(size_t i=0;i<on.size();++i)for(unsigned shift:{0u,8u,16u}){
        const float native=float((on[i]>>shift)&255),leaf=float((0x406020u>>shift)&255);
        const float expected=native*(191.f/255)+leaf*(64.f/255);
        blendError+=std::abs(float((overGrass[i]>>shift)&255)-expected);
    }
    CHECK(blendError/(on.size()*3)<1.1&&Delta(lateLeaf,overGrass)>20);
    CHECK(Save(lateLeaf,L"artifacts/grass/leaf-late-broken.png")&&Save(overGrass,L"artifacts/grass/leaf-early-correct.png"));
    CHECK(!stateErrors);auto repeated=render(true);unsigned large=0;double total=0;
    for(size_t px=0;px<on.size();++px){unsigned delta=0;for(unsigned shift:{0u,8u,16u})
        delta=std::max(delta,unsigned(std::abs(int((on[px]>>shift)&255)-int((repeated[px]>>shift)&255))));
        large+=delta>2;total+=delta;}
    printf("Repeated frame RGB delta=%u large=%u mean=%.6f\n",Delta(repeated,on),large,total/on.size());
    // Native MSAA depth rounding can flip a sub-sample at thin blade intersections.
    // Keep the affected area below 0.1% and the mean below 0.01 of one RGB
    // level even with the contrasting painted tips; whole-field shimmer fails.
    if(msaa)CHECK(Delta(repeated,on)<=32&&large<on.size()/1000&&total<on.size()*.01);
    else CHECK(Delta(repeated,on)==0);
    extraDraws=2800;const auto busy=render(true);
    printf("Busy frame delta=%u\n",Delta(busy,on));
    if(msaa)CHECK(Save(busy,L"artifacts/grass/busy-msaa.png"));
    CHECK(GrassFXFixture::started(grass)&&!GrassFXFixture::failed(grass));
    CHECK(Delta(busy,on)<=(msaa?32u:0u));extraDraws=0;
    extraDraws=2800;distantTiles=true;CHECK(Delta(render(true),on)<=(msaa?32u:0u));
    CHECK(pendingAfterTiles==1);extraDraws=0;distantTiles=false;
    if(!terrainCloud.p){
        CHECK(SUCCEEDED(d->CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,terrainCloud.out(),nullptr)));
        D3DLOCKED_RECT lock{};CHECK(SUCCEEDED(terrainCloud->LockRect(0,&lock,nullptr,0)));
        *static_cast<DWORD *>(lock.pBits)=0xffffffff;
        CHECK(SUCCEEDED(terrainCloud->UnlockRect(0)));
        const DWORD terrainCloudKind=8;
        CHECK(SUCCEEDED(terrainCloud->SetPrivateData(GrassTag,&terrainCloudKind,sizeof(terrainCloudKind),0)));
    }
    // Native terrain clouds use the same FVF, depth writes and blend-mask
    // stage as land. Replay them only in the top view and compare the roots.
    std::swap(dirt.p,terrainCloud.p);nativeLeaf=maskOnly=true;followPlayer=true;
    for(float pitch:{.35f,1.48f}){
        cameraEye[1]=13*std::sin(pitch);cameraEye[2]=player[2]-13*std::cos(pitch);camera(pitch,0);
        const auto grassOnly=render(true);
        road=pitch>1.f;
        const auto cloudLayer=render(true);
        CHECK(Delta(grassOnly,cloudLayer)<=(msaa?32u:0u)&&GrassFXFixture::surface(grass,0,8)[1]>.99f);
        road=false;
    }
    followPlayer=maskOnly=nativeLeaf=false;cameraEye[1]=2.3f;cameraEye[2]=-5;camera(.16f,0);
    std::swap(dirt.p,terrainCloud.p);
    for(float pitch:{.03f,.35f,.9f,1.46f})for(float yaw:{-.6f,0.f,.6f}){
        camera(pitch,yaw);const auto bare=render(false),blades=render(true);
        unsigned visible=0;for(size_t px=0;px<bare.size();++px)visible+=bare[px]!=blades[px];
        const auto submitted=GrassFXFixture::visible(grass),total=GrassFXFixture::count(grass);
        CHECK(submitted>0 && (pitch>1.4f ? submitted==total : submitted<total));
        printf("Grass camera pitch=%.2f yaw=%.2f visible=%u\n",pitch,yaw,visible);
        CHECK(GrassFXFixture::started(grass)&&!GrassFXFixture::failed(grass)&&visible>1000);
        CHECK(GrassFXFixture::surface(grass,0,8)[1]>.99f);
    }
    camera(.16f,0);terrainFVF=0x112;
    CHECK(render(true)!=off&&GrassFXFixture::started(grass)&&!GrassFXFixture::failed(grass));terrainFVF=0x212;
    groundTest=true;CHECK(render(true)!=off&&GrassFXFixture::surface(grass,0,8)[1]>.99f);groundTest=false;
    followPlayer=true;
    for(float x:{-12.f,0.f,12.f})for(float pitch:{.1f,.9f,1.45f}){
        cameraEye[0]=x;cameraEye[1]=10;camera(pitch,0);CHECK(render(true).size()==off.size()&&!GrassFXFixture::failed(grass));
        const auto center=GrassFXFixture::center(grass);
        CHECK(std::abs(center[0])<.083f&&std::abs(center[1]-8)<.083f);
        CHECK(GrassFXFixture::surface(grass,0,8)[1]>.99f);
    }
    followPlayer=false;cameraEye[0]=0;cameraEye[1]=2.3f;camera(.16f,0);
    // Fractional movement over steep terrain must not reseed the field or
    // collapse coverage when the local map advances by one texel.
    settings.grassSlope=60;followPlayer=true;
    for(float tilt:{.8f,1.f,1.5f}){
        Tilt=tilt;for(auto &v:vertices){v.y=Ground(v.x,v.z);const float nx=-.45f*.19f*std::cos(v.x*.19f)-Tilt,nz=.25f*.23f*std::sin(v.z*.23f);
            const float length=std::sqrt(nx*nx+nz*nz+1);v.nx=nx/length;v.ny=1/length;v.nz=nz/length;}
        CHECK(SUCCEEDED(vb->Lock(0,0,&data,0)));memcpy(data,vertices.data(),vertices.size()*sizeof(Vertex));vb->Unlock();
        unsigned minimum=Width*Height,maximum=0;
        for(int frame=0;frame<12;++frame){player[0]=frame*.035f;const auto bare=render(false),blades=render(true);
            unsigned visible=0;for(size_t px=0;px<bare.size();++px)visible+=bare[px]!=blades[px];
            minimum=std::min(minimum,visible);maximum=std::max(maximum,visible);
            CHECK(GrassFXFixture::surface(grass,0,8)[1]>.99f&&!GrassFXFixture::failed(grass));
        }
        printf("Steep terrain tilt=%.2f moving coverage=%u..%u\n",tilt,minimum,maximum);
        CHECK(minimum>10000&&maximum<minimum*1.15f);
    }
    Tilt=0;for(auto &v:vertices){v.y=Ground(v.x,v.z);const float nx=-.45f*.19f*std::cos(v.x*.19f),nz=.25f*.23f*std::sin(v.z*.23f);
        const float length=std::sqrt(nx*nx+nz*nz+1);v.nx=nx/length;v.ny=1/length;v.nz=nz/length;}
    CHECK(SUCCEEDED(vb->Lock(0,0,&data,0)));memcpy(data,vertices.data(),vertices.size()*sizeof(Vertex));vb->Unlock();
    followPlayer=false;player[0]=0;settings.grassSlope=45;
    // A camera change may include or omit a bare underlay. The visible lawn
    // layer keeps half coverage and the same geometric slope in both cases.
    followPlayer=true;
    for(float style:{0.f,1.f}){
        settings.grassStyle=style;
        for(int layers:{2,1}){
            slopeLayers=layers;
            const float pitch=layers==2?.72f:.82f;
            cameraEye[1]=13*std::sin(pitch);cameraEye[2]=player[2]-13*std::cos(pitch);camera(pitch,0);
            CHECK(render(true).size()==on.size()&&!GrassFXFixture::failed(grass));
            const auto surface=GrassFXFixture::surface(grass,0,8);
            printf("Layered lawn style=%.0f underlay=%d coverage=%.3f slope=%.3f\n",style,layers==2,surface[1],surface[2]);
            CHECK(std::abs(surface[1]-.5f)<.01f&&surface[2]>.98f);
            CHECK(std::abs(surface[0]-Ground(0,8))<.03f);
        }
    }
    slopeLayers=0;settings.grassStyle=0;followPlayer=false;
    cameraEye[1]=2.3f;cameraEye[2]=-5;camera(.16f,0);
    Com<IDirect3DTexture9> mixedSoil;CHECK(SUCCEEDED(d->CreateTexture(32,32,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,mixedSoil.out(),nullptr)));
    {D3DLOCKED_RECT lock{};CHECK(SUCCEEDED(mixedSoil->LockRect(0,&lock,nullptr,0)));
        for(int y=0;y<32;++y)for(int x=0;x<32;++x)((DWORD *)((BYTE *)lock.pBits+y*lock.Pitch))[x]=x<16?0xff8c6937:0xff8c845f;
        mixedSoil->UnlockRect(0);DWORD kind=3;CHECK(SUCCEEDED(mixedSoil->SetPrivateData(GrassTag,&kind,4,0)));}
    std::swap(art.p,mixedSoil.p);CHECK(render(true).size()==off.size()&&GrassFXFixture::started(grass)&&!GrassFXFixture::failed(grass));
    CHECK(GrassFXFixture::surface(grass,1,8)[1]<.01f&&GrassFXFixture::surface(grass,4,8)[1]>.8f);
    sourceSRGB=true;CHECK(render(true).size()==on.size());
    CHECK(GrassFXFixture::surface(grass,1,8)[1]<.01f&&GrassFXFixture::surface(grass,4,8)[1]>.8f);sourceSRGB=false;
    std::swap(art.p,mixedSoil.p);
    for(DWORD alpha:{0u,128u,255u}){road=true;roadAlpha=alpha;auto result=render(true);CHECK(result.size()==on.size()&&!GrassFXFixture::failed(grass));
        const auto sample=GrassFXFixture::surface(grass,0,8);printf("Road alpha=%lu coverage=%.3f height=%.3f\n",alpha,sample[1],sample[0]);
        CHECK(std::abs(sample[1]-(1-alpha/255.f))<.01f);CHECK(std::abs(sample[0]-Ground(0,8))<.03f);
        if(alpha==255)CHECK(Save(result,L"artifacts/grass/field-road.png"));}
    roadTest=true;CHECK(render(true).size()==on.size());CHECK(GrassFXFixture::surface(grass,0,8)[1]<.01f);roadTest=false;
    // Turning the camera can change native terrain mask mip limits. The local
    // world map must keep its own footprint and the same planted coverage.
    maskOnly=rebasedRoad=true;
    for(float pitch:{.1f,.45f,.85f}){
        camera(pitch,.29f);
        CHECK(render(true).size()==on.size());
        CHECK(GrassFXFixture::surface(grass,0,8)[1]<.01f);
    }
    camera(.16f,0);rebasedRoad=false;
    const auto fullMask=render(true);
    maskMip=3;
    const auto cameraMask=render(true);
    CHECK(GrassFXFixture::surface(grass,0,8)[1]<.01f);
    CHECK(Delta(fullMask,cameraMask)<=(msaa?32u:0u));
    maskMip=0;maskOnly=false;
    roadGradient=true;CHECK(render(true).size()==on.size()&&!GrassFXFixture::failed(grass));
    const auto left=GrassFXFixture::surface(grass,-1,8),middle=GrassFXFixture::surface(grass,0,8),right=GrassFXFixture::surface(grass,1,8);
    CHECK(left[1]>.8f&&middle[1]>.45f&&middle[1]<.55f&&right[1]<.2f);
    roadGradient=false;roadProp=true;CHECK(render(true).size()==on.size()&&!GrassFXFixture::failed(grass));
    CHECK(GrassFXFixture::surface(grass,0,8)[1]>.99f&&GrassFXFixture::contact(grass,0,8)>0);roadProp=false;
    // A raised roof/road cannot move the ground height, including a partial
    // blend. Native depth-write-disabled terrain overlays still erase blades.
    propHeight=5;roadAlpha=128;CHECK(render(true).size()==on.size());
    CHECK(std::abs(GrassFXFixture::surface(grass,0,8)[0]-Ground(0,8))<.03f);
    roadWrite=false;roadAlpha=255;CHECK(render(true).size()==on.size());CHECK(GrassFXFixture::surface(grass,0,8)[1]<.01f);
    roadWrite=true;roadProp=true;leafProp=true;CHECK(render(true).size()==on.size());
    CHECK(GrassFXFixture::surface(grass,0,8)[1]>.99f&&GrassFXFixture::contact(grass,0,8)==0);
    if(assets){
        auto module=LoadLibraryExW(L"d3dx9_43.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        using Load=HRESULT(WINAPI *)(IDirect3DDevice9 *,LPCWSTR,UINT,UINT,UINT,DWORD,D3DFORMAT,D3DPOOL,DWORD,DWORD,D3DCOLOR,void *,PALETTEENTRY *,IDirect3DTexture9 **);
        auto load=reinterpret_cast<Load>(GetProcAddress(module,"D3DXCreateTextureFromFileExW"));CHECK(load);
        Com<IDirect3DTexture9> savedDirt;std::swap(savedDirt.p,dirt.p);nativeLeaf=true;leafProp=false;
        for(const char *name:{"Obj_MaCoPrGr07.dds","Obj_MaCoPrGr1.dds","Obj_MaCoPrGr2.dds","Obj_MaCoPrGr3-01.dds",
                             "Obj_MaCoPrGr04.dds","Obj_MaCoPrGr06.dds","Obj_MaCoPrFl02-01.dds","Obj_MaCoPrFl03-2.dds",
                             "Obj_MaSaPuGrass01.DDS","Obj_NewFlbush01.dds","Obj_MaCoPrTr02-01.dds","Obj_AzriaTree01-2.dds",
                             "flaris_winter_tree01.dds","flaris_winter_tree02.dds","flaris_winter_tree03.dds",
                             "flaris_winter_arch.dds","flaris_winter_bush.dds"}){
            const std::string file=std::string(assets)+"/Model/Texture/"+name;const std::wstring wide(file.begin(),file.end());
            for(auto format:{D3DFMT_UNKNOWN,D3DFMT_A8R8G8B8}){
                CHECK(SUCCEEDED(load(d,wide.c_str(),UINT(-1),UINT(-1),1,0,format,D3DPOOL_MANAGED,1,1,0,nullptr,nullptr,dirt.out())));
                const unsigned kind=GrassFXFixture::kind(grass,dirt);CHECK(kind==2||kind==5);
                if(!strcmp(name,"Obj_MaCoPrGr04.dds")&&format==D3DFMT_A8R8G8B8){
                    // Even an unclassified faded leaf must leave the receiver intact.
                    propHeight=0;propBlend=true;roadWrite=false;roadTest=false;
                    DWORD unknown=0;CHECK(SUCCEEDED(dirt->SetPrivateData(GrassTag,&unknown,4,0)));
                    CHECK(render(true).size()==on.size()&&GrassFXFixture::contact(grass,0,8)==0);
                    CHECK(SUCCEEDED(dirt->FreePrivateData(GrassTag)));
                    propHeight=5;
                }
                if(strstr(name,"flaris_winter")) {
                    // Seasonal leaf cards also arrive with terrain's two-UV FVF.
                    // They must not erase the receiver or install a false height.
                    roadProp=false;roadWrite=roadTest=true;
                    CHECK(render(true).size()==on.size()&&!GrassFXFixture::failed(grass));
                    const auto receiver=GrassFXFixture::surface(grass,0,8);
                    CHECK(receiver[1]>.99f&&std::abs(receiver[0]-Ground(0,8))<.03f);
                    roadProp=true;
                }
                for(bool faded:{false,true}){
                    propBlend=faded;roadWrite=!faded;roadTest=!faded;
                    CHECK(render(true).size()==on.size()&&!GrassFXFixture::failed(grass));
                    CHECK(GrassFXFixture::surface(grass,0,8)[1]>.99f&&GrassFXFixture::contact(grass,0,8)==0);
                }
            }
        }
        nativeLeaf=false;leafProp=true;propBlend=false;roadWrite=true;roadTest=false;
        std::swap(savedDirt.p,dirt.p);FreeLibrary(module);
    }
    leafProp=false;CHECK(render(true).size()==on.size());
    CHECK(GrassFXFixture::surface(grass,0,8)[1]>.99f);
    const float canopy=GrassFXFixture::contact(grass,0,8);
    CHECK(std::abs((2.3f+(.5f-canopy)*1024)-Ground(0,8)-5)<.04f);
    CHECK(Save(render(true),L"artifacts/grass/high-canopy.png"));roadProp=false;propHeight=0;
    roadProp=maskOnly=true;propHeight=.31f;
    const auto beneathCanopy=render(true);
    CHECK(beneathCanopy.size()==off.size());
    unsigned shortened=0;
    for(unsigned y=348;y<385;++y)for(unsigned x=480;x<520;++x)
        shortened+=beneathCanopy[y*Width+x]!=off[y*Width+x];
    CHECK(shortened>100);
    maskOnly=false;propHeight=0;
    // Native proximity fades and surface overlays may appear only from a
    // close or steep camera angle. They must not erase world-space roots.
    followPlayer=true;roadProp=true;
    for(float pitch:{.35f,.9f,1.48f})for(bool writing:{false,true}){
        cameraEye[1]=13*std::sin(pitch);
        cameraEye[2]=player[2]-13*std::cos(pitch);
        camera(pitch,0);roadWrite=writing;propBlend=true;
        const auto bare=render(false),blades=render(true);
        CHECK(Delta(bare,blades)>20);
        CHECK(GrassFXFixture::contact(grass,0,8)==0&&GrassFXFixture::surface(grass,0,8)[1]>.99f);
    }
    followPlayer=false;cameraEye[1]=2.3f;cameraEye[2]=-5;camera(.16f,0);
    roadWrite=true;propBlend=false;
    CHECK(render(true).size()==on.size());
    const float lowContact=GrassFXFixture::contact(grass,0,8);CHECK(lowContact>0);
    doubleProp=true;CHECK(render(true).size()==on.size());
    CHECK(std::abs(GrassFXFixture::contact(grass,0,8)-lowContact)<.00001f);doubleProp=false;
    paving=true;propHeight=.65f;doubleProp=true;
    CHECK(render(true).size()==on.size());
    const float pavingContact=GrassFXFixture::contact(grass,0,8);
    CHECK(pavingContact>1&&std::abs((2.3f+(pavingContact-1.5f)*1024)-Ground(0,8)-.65f)<.04f);
    paving=false;propHeight=0;doubleProp=false;
    roadProp=propBlend=false;roadWrite=true;
    road=false;
    // The Flaris terrain submits paving and lawn as layers on the same ground.
    // Only the visible layer contributes to coverage, while a paving mesh still
    // blocks the roots regardless of its submission order (checked above).
    for(float style:{0.f,1.f}){
        settings.grassStyle=style;
        pavingUnderlay=true;
        CHECK(render(true).size()==on.size()&&!GrassFXFixture::failed(grass));
        CHECK(GrassFXFixture::contact(grass,2,8)==0);
        CHECK(GrassFXFixture::surface(grass,2,8)[1]>.99f&&GrassFXFixture::surface(grass,-2,8)[1]>.99f);
        pavingUnderlay=false;
        road=paving=maskOnly=true;
        for(int alpha:{255,192,128,64}){
            roadAlpha=alpha;
            CHECK(render(true).size()==on.size()&&!GrassFXFixture::failed(grass));
            const auto surface=GrassFXFixture::surface(grass,0,8);
            CHECK(std::abs(surface[1]-(1-2*alpha/255.f))<.01f&&surface[2]>.98f);
            CHECK(GrassFXFixture::contact(grass,0,8)==0&&GrassFXFixture::surface(grass,4,8)[1]>.99f);
        }
        road=paving=maskOnly=false;
    }
    roadAlpha=255;settings.grassStyle=0;
    waterMask=true;waterY=.15f;
    const auto flooded=render(true);
    CHECK(GrassFXFixture::contact(grass,0,8)>2);
    CHECK(GrassFXFixture::contact(grass,2,1)==0); // Stepping above the water line stays dry.
    CHECK(GrassFXFixture::contact(grass,5,8)==0);
    CHECK(Delta(on,flooded)>20);
    CHECK(Save(flooded,L"artifacts/grass/field-water-mask.png"));
    waterMask=false;
    // Grass can be committed before the native water draw. A map plane
    // still removes all submerged coverage on its side of the tile edge.
    GrassFXFixture::tileWater(grass,true);
    followPlayer=refinementBoundary=true;worldKey=1;
    for(float style:{0.f,1.f}){
        settings.grassStyle=style;
        CHECK(render(true).size()==on.size()&&!GrassFXFixture::failed(grass));
        CHECK(GrassFXFixture::surface(grass,2,8)[1]==0);
        CHECK(GrassFXFixture::surface(grass,-2,8)[1]>.99f);
    }
    worldKey=2;
    CHECK(render(true).size()==on.size()&&GrassFXFixture::surface(grass,2,8)[1]>.99f);
    followPlayer=refinementBoundary=false;worldKey=0;settings.grassStyle=0;
    GrassFXFixture::tileWater(grass,false);
    Com<IDirect3DTexture9> snowy;CHECK(SUCCEEDED(d->CreateTexture(32,32,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,snowy.out(),nullptr)));
    {D3DLOCKED_RECT lock{};CHECK(SUCCEEDED(snowy->LockRect(0,&lock,nullptr,0)));
        for(int y=0;y<32;++y)for(int x=0;x<32;++x)((DWORD *)((BYTE *)lock.pBits+y*lock.Pitch))[x]=0xffd8e4ee;
        snowy->UnlockRect(0);DWORD kind=4;snowy->SetPrivateData(GrassTag,&kind,4,0);}
    std::swap(art.p,snowy.p);settings.grassSnow=false;const auto noSnow=render(true);
    CHECK(!GrassFXFixture::started(grass)&&Delta(noSnow,render(false))<=(msaa?2u:0u));
    settings.grassSnow=true;const auto snowGrass=render(true);CHECK(GrassFXFixture::started(grass)&&!GrassFXFixture::failed(grass));
    settings.grassGroundTint=true;
    const auto adaptedSnow=render(true);
    CHECK(adaptedSnow.size()==snowGrass.size()&&Delta(adaptedSnow,noSnow)>20&&GrassFXFixture::surface(grass,0,8)[3]<-1);
    settings.grassGroundTint=false;
    CHECK(GrassFXFixture::surface(grass,0,8)[1]>.99f&&GrassFXFixture::surface(grass,0,8)[3]<0&&Delta(noSnow,snowGrass)>20);
    CHECK(Save(noSnow,L"artifacts/grass/snow-grass-off.png")&&Save(snowGrass,L"artifacts/grass/snow-grass-on.png"));
    lightingCase=1;const auto pinkSnow=render(true);CHECK(Save(pinkSnow,L"artifacts/grass/snow-grass-sunset.png"));
    lightingCase=2;const auto nightSnow=render(true);CHECK(Save(nightSnow,L"artifacts/grass/snow-grass-night.png"));
    auto lightness=[](const std::vector<DWORD> &pixels){double sum=0;
        for(UINT y=400;y<650;++y)for(UINT x=150;x<850;++x){const DWORD p=pixels[y*Width+x];sum+=((p>>16)&255)*.2126+((p>>8)&255)*.7152+(p&255)*.0722;}return sum;};
    CHECK(lightness(nightSnow)<lightness(pinkSnow)*.65);lightingCase=0;
    settings.grassSnow=false;CHECK(Delta(noSnow,render(true))<=(msaa?2u:0u)&&!GrassFXFixture::started(grass));std::swap(art.p,snowy.p);
    settings.grassSnow=true;worldKey=42;std::swap(art.p,snowy.p);CHECK(render(true).size()==on.size());std::swap(art.p,snowy.p);
    const auto winterSoil=render(true);worldKey=43;const auto summerSoil=render(true);
    CHECK(Delta(winterSoil,summerSoil)>20);worldKey=0;settings.grassSnow=false;
    settings.grassStyle=1;settings.grassSnow=true;std::swap(art.p,snowy.p);
    const auto simpleSnow=render(true);
    CHECK(GrassFXFixture::started(grass)&&!GrassFXFixture::failed(grass)&&GrassFXFixture::hasLeafArt(grass));
    CHECK(Save(simpleSnow,L"artifacts/grass/field-simple-snow.png"));
    std::swap(art.p,snowy.p);const auto simpleSummer=render(true);
    CHECK(Delta(simpleSnow,simpleSummer)>20);
    for(float style:{0.f,1.f}){
        settings.grassStyle=style;
        const auto summer=render(true);
        flaris=true;
        CHECK(Delta(render(true),summer)<=(msaa?32u:0u));
        settings.winterGround=true;
        const auto flarisSnow=render(true);
        CHECK(Delta(flarisSnow,summer)>32);
        settings.grassSnow=false;
        CHECK(Delta(render(true),summer)<=(msaa?32u:0u));
        flaris=false;settings.winterGround=false;settings.grassSnow=true;
    }
    const float savedWidth=settings.grassWidth;
    settings.grassWidth=.01f;const auto narrowModel=render(true);const auto narrowCount=GrassFXFixture::count(grass);
    settings.grassWidth=.08f;const auto wideModel=render(true);
    CHECK(Delta(narrowModel,wideModel)>20&&GrassFXFixture::count(grass)<narrowCount);
    settings.grassWidth=savedWidth;settings.grassDistance=100;settings.grassDensity=3;
    CHECK(render(true).size()==on.size()&&!GrassFXFixture::failed(grass)&&GrassFXFixture::hasOriginalModel(grass));
    CHECK(GrassFXFixture::count(grass)<5000&&grass.bytes()<24*1024*1024);
    settings.grassDistance=40;settings.grassDensity=1.25f;
    settings.grassStyle=0;settings.grassSnow=false;
    settings.grassHeight=.2f;auto shortGrass=render(true);settings.grassHeight=.95f;auto tallGrass=render(true);CHECK(shortGrass!=tallGrass);
    CHECK(Save(shortGrass,L"artifacts/grass/field-short.png")&&Save(tallGrass,L"artifacts/grass/field-tall.png"));
    settings.grassHeight=.55f;
    for(int q=0;q<3;++q){settings.grassQuality=float(q);auto result=render(true);CHECK(!GrassFXFixture::failed(grass)&&GrassFXFixture::count(grass)>0&&result!=off);}
    settings.grassQuality=2;settings.grassDistance=100;settings.grassDensity=3;
    CHECK(render(true).size()==on.size()&&!GrassFXFixture::failed(grass));CHECK(GrassFXFixture::count(grass)<=80000&&grass.bytes()<24*1024*1024);
    settings.grassDistance=40;settings.grassDensity=1.25f;settings.grassWind=.5f;
    const auto windy=render(true);Sleep(80);CHECK(windy!=render(true));settings.grassWind=0;
    settings.grassStyle=1;grass.invalidate();CHECK(!grass.bytes());
    CHECK(render(true).size()==on.size()&&!GrassFXFixture::failed(grass)&&GrassFXFixture::hasLeafArt(grass));
    // The mask must use the same draw and MSAA coverage as both grass styles.
    settings.ssao=true;
    for(float style : {0.f,1.f}){
        settings.grassStyle=style;
        const auto masked=render(true);
        CHECK(grass.coverage()!=nullptr);
        Com<IDirect3DSurface9> coverage,copy;
        CHECK(SUCCEEDED(grass.coverage()->GetSurfaceLevel(0,coverage.out())));
        CHECK(SUCCEEDED(d->CreateOffscreenPlainSurface(Width,Height,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,copy.out(),nullptr)));
        CHECK(SUCCEEDED(d->GetRenderTargetData(coverage,copy)));
        D3DLOCKED_RECT pixels{};
        CHECK(SUCCEEDED(copy->LockRect(&pixels,nullptr,D3DLOCK_READONLY)));
        unsigned marked=0;
        for(UINT y=0;y<Height;++y)for(UINT x=0;x<Width;++x)
            marked+=static_cast<BYTE *>(pixels.pBits)[y*pixels.Pitch+x*4+2]>32;
        copy->UnlockRect();
        CHECK(marked>1000 && marked<Width*Height*9/10);
        settings.ssao=false;
        const auto unmasked=render(true);
        // As with repeated grass renders above, MSAA can move isolated edge samples.
        CHECK(grass.coverage()==nullptr && Delta(masked,unmasked)<=(msaa?32u:0u));
        unsigned changes=0;
        for(size_t i=0;i<masked.size();++i)
            for(unsigned shift:{0u,8u,16u})
                changes+=std::abs(int((masked[i]>>shift)&255)-int((unmasked[i]>>shift)&255))>2;
        CHECK(changes<Width*Height/500);
        settings.ssao=true;
    }
    settings.ssao=false;
    // Measure sky transmission through grass independently of the blade color.
    cameraEye[1]=.58f;camera(-.06f,0);
    for(float style:{0.f,1.f}){
        settings.grassStyle=style;
        skyColor=0xffffffff;
        const auto bare=render(false),bright=render(true);
        skyColor=0xff000000;
        const auto dark=render(true);
        CHECK(bare.size()==on.size() && bright.size()==on.size() && dark.size()==on.size());
        unsigned edges=0,solid=0;
        for(size_t i=0;i<bare.size();++i)if((bare[i]&0xffffff)==0xffffff){
            const int transmission=int(bright[i]&255)-int(dark[i]&255);
            edges+=transmission<240;
            solid+=transmission<64;
        }
        printf("Horizon grass style %.0f: %u dense pixels of %u against sky\n",style,solid,edges);
        CHECK(Save(bright,style?L"artifacts/grass/simple-sky.png":L"artifacts/grass/detailed-sky.png"));
        CHECK(edges>100 && solid>0);
    }
    skyColor=0xff9aaeb7;
    cameraEye[1]=2.3f;camera(.16f,0);
    // Equipment alone needs coverage even when SSAO and shadows are off.
    settings.localLighting=settings.sfx=settings.characterLights=true;
    CHECK(render(true).size()==on.size() && grass.coverage());
    // World lighting needs the same mask even with all equipment effects disabled.
    settings.characterLights=settings.sfx=false;
    for(float style:{0.f,1.f}){
        settings.grassStyle=style;
        CHECK(render(true).size()==on.size() && grass.coverage());
    }
    settings.localLighting=false;
    CHECK(render(true).size()==on.size() && !grass.coverage());
    // Fog composition must recognize grass at sky edges even without SSAO or shadows.
    settings.sky=settings.fog=true;
    for(float style:{0.f,1.f}){
        settings.grassStyle=style;
        CHECK(render(true).size()==on.size() && grass.coverage());
    }
    settings.sky=settings.fog=false;
    // Snow-only rendering uses the same height and contact fields as grass.
    grass.invalidate();
    settings.grass=false;settings.grassStyle=0;
    followPlayer=true;player[0]=0;player[1]=Ground(0,8);player[2]=8;
    cameraEye[0]=0;cameraEye[1]=4.6f;cameraEye[2]=-5;camera(.26f,0);
    flaris=true;worldKey=1;
    const auto bare=render(false);
    CHECK(Delta(bare,render(true))<=(msaa?2u:0u)&&!GrassFXFixture::drifts(grass));
    settings.snowDrifts=true;
    std::swap(art.p,snowy.p);
    const auto serverWinterDrifts=render(true);
    CHECK(GrassFXFixture::drifts(grass));
    std::swap(art.p,snowy.p);
    grass.beginFrame(false,nullptr,0,false);
    const auto drifts=render(true);
    CHECK(GrassFXFixture::drifts(grass)&&GrassFXFixture::count(grass)==0&&Delta(drifts,bare)>30);
    player[1]+=4;const auto airborneDrifts=render(true);player[1]-=4;
    printf("Snow compression versus flying: RGB delta=%u\n",Delta(drifts,airborneDrifts));
    CHECK(Delta(drifts,airborneDrifts)>8);
    const auto repeatedDrifts=render(true);
    CHECK(repeatedDrifts.size()==drifts.size());
    size_t driftChanges=0;
    for(size_t i=0;i<drifts.size();++i){
        bool changed=false;
        for(unsigned shift:{0u,8u,16u})
            changed|=std::abs(int((drifts[i]>>shift)&255)-int((repeatedDrifts[i]>>shift)&255))>8;
        driftChanges+=changed;
    }
    // The existing MSAA fixture permits localized resolve/raster differences.
    printf("Repeated snow frame: %zu changed pixels above eight levels.\n",driftChanges);
    CHECK(driftChanges<=(msaa?drifts.size()/500:0));
    // Opaque bank interiors must retain the same color over green and brown
    // ground. Probe the actual snow geometry, excluding its blended fringe.
    {
        Com<IDirect3DTexture9> brown;
        CHECK(SUCCEEDED(d->CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,brown.out(),nullptr)));
        D3DLOCKED_RECT lock{};CHECK(SUCCEEDED(brown->LockRect(0,&lock,nullptr,0)));
        *static_cast<DWORD *>(lock.pBits)=0xffb56b38;CHECK(SUCCEEDED(brown->UnlockRect(0)));
        const DWORD kind=1;CHECK(SUCCEEDED(brown->SetPrivateData(GrassTag,&kind,sizeof(kind),0)));
        std::swap(art.p,brown.p);const auto overBrown=render(true);
        const char source[]=R"(
            float4 main(float4 shape:TEXCOORD1):COLOR0 {
                clip(shape.x-.2);clip(shape.y-.999);return float4(1,0,1,1);
            })";
        const auto compiler=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);CHECK(compiler);
        const auto compile=reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(compiler,"D3DCompile"));CHECK(compile);
        Com<ID3DBlob> code,errors;
        CHECK(SUCCEEDED(compile(source,sizeof(source)-1,nullptr,nullptr,nullptr,"main","ps_3_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.out(),errors.out())));
        Com<IDirect3DPixelShader9> probe;
        CHECK(SUCCEEDED(d->CreatePixelShader(static_cast<const DWORD *>(code->GetBufferPointer()),probe.out())));
        code.out();errors.out();FreeLibrary(compiler);
        GrassFXFixture::swapSnowProgram(grass,probe);const auto mask=render(true);
        GrassFXFixture::swapSnowProgram(grass,probe);std::swap(art.p,brown.p);
        size_t samples=0,changed=0;
        for(size_t i=0;i<mask.size();++i)if((mask[i]&0xffffff)==0xff00ff){
            // MSAA can resolve a different mix of overlapping banks at the
            // silhouette. Require a fully covered 3x3 interior in that mode.
            if(msaa){
                if(i<Width||i+Width>=mask.size()||i%Width==0||i%Width==Width-1)continue;
                bool interior=true;
                for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x)
                    interior&=(mask[i+y*int(Width)+x]&0xffffff)==0xff00ff;
                if(!interior)continue;
            }
            ++samples;unsigned difference=0;
            for(unsigned shift:{0u,8u,16u})difference=std::max(difference,unsigned(std::abs(int((overBrown[i]>>shift)&255)-int((repeatedDrifts[i]>>shift)&255))));
            changed+=difference>6;
        }
        printf("Snow ground-color independence: samples=%zu changed=%zu\n",samples,changed);
        CHECK(samples>1000&&changed==0);
    }
    // Both snowy ground cover passes must retain native blue night lighting,
    // including ambient levels below the old 0.12 gray floor.
    lightingCase=2;const auto nightDrifts=render(true);
    CHECK(GrassFXFixture::groundAmbient(grass)<.04f);
    double red=0,blue=0;
    for(size_t i=0;i<drifts.size();++i)if(std::abs(int((drifts[i]>>8)&255)-int((bare[i]>>8)&255))>12){
        red+=(nightDrifts[i]>>16)&255;blue+=nightDrifts[i]&255;
    }
    CHECK(blue>red*1.35);lightingCase=0;
    auto snowPixels=[&](const auto &image){
        size_t count=0;
        for(size_t i=0;i<bare.size();++i)
            count+=int((image[i]>>8)&255)>int((bare[i]>>8)&255)+8;
        return count;
    };
    const auto count=snowPixels(drifts);
    CHECK(count>1000);
    // Soil can be the first and only terrain pass. It must provide height and
    // slope for Flaris drifts without acquiring grass coverage, even when the
    // server's snowy grass atlas is absent from the whole local receiver map.
    DWORD soilKind=9;art->SetPrivateData(GrassTag,&soilKind,sizeof(soilKind),0);
    settings.snowDrifts=false;settings.grass=true;
    const auto soilBare=render(false),soilWithoutSnow=render(true);
    CHECK(Delta(soilBare,soilWithoutSnow)<=(msaa?2u:0u)&&!GrassFXFixture::started(grass));
    settings.snowDrifts=true;settings.grass=false;
    const auto soilSnow=render(true);
    const auto soilSurface=GrassFXFixture::surface(grass,0,8);
    CHECK(GrassFXFixture::drifts(grass)&&Delta(soilBare,soilSnow)>30&&soilSurface[1]==0&&soilSurface[2]>.93f);
    flaris=false;worldKey=42;
    CHECK(Delta(soilBare,render(true))<=(msaa?2u:0u)&&!GrassFXFixture::drifts(grass));
    flaris=true;worldKey=1;soilKind=1;art->SetPrivateData(GrassTag,&soilKind,sizeof(soilKind),0);
    // An unrecognized opaque native ground base must supply flat snow height,
    // but it must not start grass or be accepted outside Flaris.
    soilKind=0;art->SetPrivateData(GrassTag,&soilKind,sizeof(soilKind),0);
    const auto unknownGround=render(true);
    CHECK(GrassFXFixture::drifts(grass)&&Delta(unknownGround,soilBare)>30&&GrassFXFixture::surface(grass,0,8)[2]>.93f);
    settings.snowDrifts=false;settings.grass=true;CHECK(Delta(render(true),soilBare)<=(msaa?2u:0u));
    settings.snowDrifts=true;settings.grass=false;
    soilKind=1;art->SetPrivateData(GrassTag,&soilKind,sizeof(soilKind),0);
    road=paving=maskOnly=true;
    const auto snowNearPaving=render(true);
    CHECK(GrassFXFixture::drifts(grass)&&snowPixels(snowNearPaving)<count);
    road=paving=maskOnly=false;
    waterMask=true;waterY=1.1f;
    const auto snowNearWater=render(true);
    CHECK(GrassFXFixture::drifts(grass)&&snowPixels(snowNearWater)<count);
    waterMask=false;
    settings.grass=true;refinementBoundary=true;
    const auto earlyGrassAndSnow=render(true);
    CHECK(grassBeforeMist&&GrassFXFixture::drifts(grass));
    waterMask=true;
    CHECK(Delta(earlyGrassAndSnow,render(true))>20&&grassBeforeMist&&GrassFXFixture::drifts(grass));
    waterMask=refinementBoundary=settings.grass=false;
    for(int effect:{1,2}){
        translucentEffect=effect;earlyGrass=true;coverBeforeEffect=false;
        const auto composited=render(true);
        CHECK(coverBeforeEffect&&GrassFXFixture::drifts(grass));
        earlyGrass=false;const auto incorrect=render(true);
        CHECK(Delta(composited,incorrect)>12);
    }
    translucentEffect=0;earlyGrass=true;
    for(float angle:{0.f,.78539816f,1.57079633f,2.35619449f}){
        const float dx=std::cos(angle),dz=std::sin(angle);
        float a[]={-6*dx,0,8-6*dz},b[]={6*dx,0,8+6*dz};a[1]=Ground(a[0],a[2]);b[1]=Ground(b[0],b[2]);
        CHECK(SUCCEEDED(d->BeginScene()));const auto field=GrassFXFixture::pressureSegment(grass,a,b);CHECK(SUCCEEDED(d->EndScene()));
        CHECK(!field.empty());
        for(float t:{.2f,.5f,.8f}){
            const float x=std::lerp(a[0],b[0],t),z=std::lerp(a[2],b[2],t);
            CHECK(GrassFXFixture::pressureAt(grass,field,x,z)>.85f);
            CHECK(GrassFXFixture::pressureAt(grass,field,x-2*dz,z+2*dx)<.01f);
        }
        a[1]+=4;b[1]+=4;
        CHECK(SUCCEEDED(d->BeginScene()));const auto flying=GrassFXFixture::pressureSegment(grass,a,b);CHECK(SUCCEEDED(d->EndScene()));
        CHECK(!flying.empty()&&GrassFXFixture::pressureAt(grass,flying,0,8)<.01f);
    }
    // Measure the production vertex shader's base against captured terrain.
    // A broad bank must follow a hillside far above/below its origin.
    {
        const char source[]=R"(
            sampler2D Ground:register(s0);float4 Map:register(c5);
            float4 main(float3 world:TEXCOORD0,float4 shape:TEXCOORD1):COLOR0 {
                clip(shape.x-.16);
                float2 uv=.5+(world.xz-Map.xy)*float2(1,-1)/(2*Map.z);
                float4 surface=tex2D(Ground,uv);clip(surface.b-.8);
                float error=abs(world.y-shape.x-surface.r);
                return error>.18||shape.w<.9999||abs(world.x)<1.8?float4(1,0,1,1):float4(0,1,0,1);
            })";
        const auto compiler=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);CHECK(compiler);
        const auto compile=reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(compiler,"D3DCompile"));CHECK(compile);
        Com<ID3DBlob> code,errors;
        CHECK(SUCCEEDED(compile(source,sizeof(source)-1,nullptr,nullptr,nullptr,"main","ps_3_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.out(),errors.out())));
        Com<IDirect3DPixelShader9> probe;
        CHECK(SUCCEEDED(d->CreatePixelShader(static_cast<const DWORD *>(code->GetBufferPointer()),probe.out())));
        code.out();errors.out();FreeLibrary(compiler);
        GrassFXFixture::swapSnowProgram(grass,probe);
        // The road spans x = +/-1.5. Thick snow must taper before the
        // paving boundary even when the pixel shader does no masking.
        road=paving=maskOnly=true;
        for(float tilt:{.45f,-.45f}){
            Tilt=tilt;
            for(auto &v:vertices){v.y=Ground(v.x,v.z);const float nx=-.45f*.19f*std::cos(v.x*.19f)-Tilt,nz=.25f*.23f*std::sin(v.z*.23f);
                const float length=std::sqrt(nx*nx+nz*nz+1);v.nx=nx/length;v.ny=1/length;v.nz=nz/length;}
            CHECK(SUCCEEDED(vb->Lock(0,0,&data,0)));memcpy(data,vertices.data(),vertices.size()*sizeof(Vertex));CHECK(SUCCEEDED(vb->Unlock()));
            cameraEye[1]=12;cameraEye[2]=-10;camera(.55f,0);player[1]=Ground(player[0],player[2]);
            const auto measured=render(true);size_t valid=0,floating=0;
            for(DWORD px:measured){const auto r=(px>>16)&255,g=(px>>8)&255,b=px&255;
                valid+=g>200&&r<30&&b<30;floating+=r>200&&b>200&&g<30;}
            printf("Broad snow hillside: tilt=%.2f grounded=%zu floating=%zu\n",tilt,valid,floating);
            if(floating)CHECK(Save(measured,L"artifacts/adaptive-snow/hillside-probe.png"));
            CHECK(valid>1000&&floating==0);
        }
        GrassFXFixture::swapSnowProgram(grass,probe);
        road=paving=maskOnly=false;
        Tilt=0;for(auto &v:vertices){v.y=Ground(v.x,v.z);const float nx=-.45f*.19f*std::cos(v.x*.19f),nz=.25f*.23f*std::sin(v.z*.23f);
            const float length=std::sqrt(nx*nx+nz*nz+1);v.nx=nx/length;v.ny=1/length;v.nz=nz/length;}
        CHECK(SUCCEEDED(vb->Lock(0,0,&data,0)));memcpy(data,vertices.data(),vertices.size()*sizeof(Vertex));CHECK(SUCCEEDED(vb->Unlock()));
        cameraEye[1]=4.6f;cameraEye[2]=-5;camera(.26f,0);player[1]=Ground(player[0],player[2]);
    }
    flaris=false;worldKey=3;
    CHECK(Delta(bare,render(true))<=(msaa?2u:0u)&&!GrassFXFixture::drifts(grass));
    worldKey=2;std::swap(art.p,snowy.p);
    const auto azriaBare=render(false),azriaDrifts=render(true);
    CHECK(GrassFXFixture::drifts(grass)&&Delta(azriaBare,azriaDrifts)>8);
    std::swap(art.p,snowy.p);
    if(!msaa&&!mixed)
        CHECK(Save(bare,L"artifacts/adaptive-snow/runtime-off.png")&&
              Save(drifts,L"artifacts/adaptive-snow/runtime-on.png")&&
              Save(snowNearPaving,L"artifacts/adaptive-snow/runtime-paving-mask.png"));
    settings.snowDrifts=false;
    CHECK(!grass.pending()&&grass.bytes()>0);
    CHECK(Delta(bare,render(false))<=(msaa?2u:0u)&&grass.bytes()==0);
    CHECK(!stateErrors);
    puts("PASS: independent 3D snow, stable placement, terrain/paving/water masks, Azria, and resource release.");
    puts("PASS: instanced grass on native buffered terrain with preserved source geometry.");return 0;
}
