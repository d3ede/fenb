#include "grass.hpp"
#include "performance/effect_reads.hpp"
#include "terrain_capture.hpp"
#ifdef FENB_DIAGNOSTICS
#include "pipeline_probe.hpp"
#endif
#include "grass_bounds.hpp"
#include "grass_card.hpp"
#include "understory_berries.hpp"
#include <generated/grass_model.hpp>
#include <generated/marsh_art.hpp>
#include "generated/grass_catalog.hpp"
#include "generated/foliage_catalog.hpp"
#include "generated/material_catalog.hpp"
#include "generated/surface_catalog.hpp"
#include <generated/grass_capture_vs.hpp>
#include <generated/grass_capture_ps.hpp>
#include <generated/grass_blade_vs.hpp>
#include <generated/grass_blade_adapted_vs.hpp>
#include <generated/grass_blade_ps.hpp>
#include <generated/grass_model_vs.hpp>
#include <generated/grass_model_ps.hpp>
#include <generated/understory_vs.hpp>
#include <generated/understory_ps.hpp>
#include <generated/snow_drift_vs.hpp>
#include <generated/snow_drift_ps.hpp>
#include <generated/snow_pressure_ps.hpp>
#include <generated/bush_varieties.hpp>
#include <cstring>

namespace {
constexpr D3DSAMPLERSTATETYPE AddressModes[]={D3DSAMP_ADDRESSU,D3DSAMP_ADDRESSV};
struct BladeVertex {float side,t,angle,seed,radius,style,height;};
struct Cell {float x,z;};
constexpr float SnowSpacing=5.25f,FlarisSnowSpacing=12.f,SnowDistance=68.f,SnowExtent=21.f;
D3DMATRIX Identity(){D3DMATRIX m{};m._11=m._22=m._33=m._44=1;return m;}
D3DMATRIX Multiply(const D3DMATRIX &a,const D3DMATRIX &b){D3DMATRIX m{};
    for(int r=0;r<4;++r)for(int c=0;c<4;++c)for(int k=0;k<4;++k)m.m[r][c]+=a.m[r][k]*b.m[k][c];return m;}
float Random(unsigned &s){s^=s<<13;s^=s>>17;s^=s<<5;return (s&65535)/65535.f;}
void Color(DWORD v,float *out){for(int i=0;i<3;++i)out[i]=float((v>>(16-i*8))&255)/255;out[3]=1;}
// Bound all four camera rays in XZ. This wedge is valid at any terrain
// height. If the view includes the vertical, keep the full ring.
struct GrassView {
    float x=0,z=0,side=0,forward=0;
    GrassView(const D3DMATRIX &v,const D3DMATRIX &p) {
        const float h=std::hypot(v._13,v._33);
        if(h<.001f||p._11<=0||p._22<=0||p._12||p._21||p._14||p._24||p._41||p._42)return;
        x=v._13/h;z=v._33/h;
        float nearest=h,wide=0;
        for(float u:{-1.f,1.f})for(float w:{-1.f,1.f}){
            const float dx=(u-p._31)/p._11,dz=(w-p._32)/p._22;
            const float rx=dx*v._11+dz*v._12+v._13,rz=dx*v._31+dz*v._32+v._33;
            nearest=std::min(nearest,x*rx+z*rz);
            wide=std::max(wide,std::abs(z*rx-x*rz));
        }
        if(nearest<=0)return;
        const float scale=1/std::hypot(nearest,wide);
        side=nearest*scale;forward=wide*scale;
    }
    bool includes(float dx,float dz,float radius) const {
        return side*std::abs(z*dx-x*dz)<=forward*(x*dx+z*dz)+radius;
    }
};
struct StreamFrequencies {
    IDirect3DDevice9 *d;UINT values[2]{1,1};
    explicit StreamFrequencies(IDirect3DDevice9 *device):d(device){for(int i=0;i<2;++i)d->GetStreamSourceFreq(i,values+i);}
    ~StreamFrequencies(){for(int i=0;i<2;++i)d->SetStreamSourceFreq(i,values[i]);}
};
struct VertexProcessing {
    IDirect3DDevice9 *d;BOOL software;
    explicit VertexProcessing(IDirect3DDevice9 *device):d(device),software(device->GetSoftwareVertexProcessing()){
        if(software)d->SetSoftwareVertexProcessing(FALSE);
    }
    ~VertexProcessing(){if(software)d->SetSoftwareVertexProcessing(TRUE);}
};
}
GrassFX::~GrassFX(){invalidate();if(hash_)BCryptCloseAlgorithmProvider(hash_,0);}
size_t GrassFX::bytes() const {
    size_t plants=plantCellCount_*sizeof(Cell);
    if(wetlands_.texture.p)plants+=wetlands::Side*wetlands::Side*4;
    if(marshArt_.p)plants+=sizeof(MarshArt)+marsh_.vertices*sizeof(grass_model::Vertex)+
        marsh_.triangles*3*sizeof(WORD)+marsh_.count*sizeof(Root);
    for (const auto &plant:plants_) plants+=plant.bytes;
    if(bushVarietyTextures_.back().p)plants+=sizeof(bush_art::Textures);
    const size_t snow=(snow_.vertices+snow_.count)*sizeof(Cell)+snow_.triangles*3*sizeof(WORD);
    const auto maskBytes=coverage_.p ? size_t(coverageDesc_.Width)*coverageDesc_.Height*4*
        (1+unsigned(coverageDesc_.MultiSampleType)) : 0;
    return maskBytes+(ground_.p?size_t(resolution_)*resolution_*20:0)+(snowPressure_.p?size_t(SnowPressureResolution)*SnowPressureResolution*4:0)+bufferBytes_+plants+snow+
        ((leafArt_.p?1:0)+(winterArt_.p?1:0))*grass_card::TextureBytes;
}
bool GrassFX::supported(){
    if(checked_)return capable_;
    checked_=true;D3DCAPS9 caps{};D3DDEVICE_CREATION_PARAMETERS cp{};Com<IDirect3D9> root;D3DDISPLAYMODE mode{};
    if(FAILED(device_->GetDeviceCaps(&caps))||caps.VertexShaderVersion<D3DVS_VERSION(3,0)||
        caps.PixelShaderVersion<D3DPS_VERSION(3,0)||FAILED(device_->GetCreationParameters(&cp))||
        (cp.BehaviorFlags&D3DCREATE_SOFTWARE_VERTEXPROCESSING)||FAILED(device_->GetDirect3D(root.out()))||
        FAILED(root->GetAdapterDisplayMode(cp.AdapterOrdinal,&mode)))return false;
    const auto format=D3DFMT_A32B32G32R32F;
    capable_=SUCCEEDED(root->CheckDeviceFormat(cp.AdapterOrdinal,cp.DeviceType,mode.Format,
        D3DUSAGE_RENDERTARGET|D3DUSAGE_QUERY_VERTEXTEXTURE|D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING,D3DRTYPE_TEXTURE,format));
    capable_=capable_&&(caps.PrimitiveMiscCaps&D3DPMISCCAPS_BLENDOP)&&SUCCEEDED(root->CheckDeviceFormat(cp.AdapterOrdinal,
        cp.DeviceType,mode.Format,D3DUSAGE_RENDERTARGET|D3DUSAGE_QUERY_VERTEXTEXTURE|
        D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING,D3DRTYPE_TEXTURE,D3DFMT_R32F));
    return capable_;
}
void GrassFX::invalidate(){
    for(auto *c:pending_)c->clear();pending_.clear();groundSurface_.out();ground_.out();worldTarget_.out();worldDepth_.out();
    coverageReady_=false;coverageMS_.out();coverageSurface_.out();coverage_.out();
    contactSurface_.out();contacts_.out();leafArt_.out();winterArt_.out();
    captureVS_.out();capturePS_.out();bladeVS_.out();adaptedBladeVS_.out();bladePS_.out();declaration_.out();
    modelVS_.out();modelPS_.out();modelDeclaration_.out();
    wetlands_.reset();marshArt_.out();marsh_.mesh.out();marsh_.instances.out();marsh_.indices.out();
    marsh_.count=0;marsh_.roots.clear();waterField_=marshFrame_=marshFailed_=false;
    for(auto &b:bands_){b.mesh.out();b.instances.out();b.indices.out();b.count=b.vertices=b.triangles=b.visible=0;std::vector<Root>().swap(b.roots);}
    snow_.mesh.out();snow_.instances.out();snow_.indices.out();
    snow_.count=snow_.vertices=snow_.triangles=0;
    snowSegments_=snowImprintCount_=0;
    snowVS_.out();snowPS_.out();snowDeclaration_.out();snowFrame_=snowRendered_=snowFailed_=false;
    snowPressure_.out();snowPressureSurface_.out();snowPressurePS_.out();
    for(auto &plant:plants_){
        plant.art.out();plant.vertices.out();plant.indices.out();plant.motion.clear();
        plant.bytes=0;plant.attempted=false;
    }
    for(auto &art:bushVarietyTextures_)art.out();
    bushVarietiesAttempted_=false;
    plantCells_.out();plantVS_.out();plantPS_.out();plantDeclaration_.out();
    plantCellCount_=0;understoryFrame_=plantProgramsFailed_=false;
    resolution_=0;bufferBytes_=0;builtQuality_=-1;initialized_=started_=rendered_=false;clear_=true;failed_=false;checked_=false;
}
void GrassFX::beginFrame(bool enabled,const float *player,uint64_t worldKey,bool flaris,bool localLightingEnabled,bool fastContacts){
    fastContacts_=fastContacts;
    localLightingEnabled_=localLightingEnabled;
    coverageReady_=false;
    flaris_=flaris;
    if(!flaris){snowPressureSurface_.out();snowPressure_.out();}
    understoryFrame_=snowFrame_=snowRendered_=false;
    for(auto *c:pending_)c->clear();pending_.clear();worldTarget_.out();worldDepth_.out();initialized_=started_=rendered_=false;clear_=true;
    if(!enabled&&enabled_)invalidate();
    enabled_=enabled;
    contactClear_=true;contactTarget_=false;
    if(!worldKey||worldKey!=worldKey_){winter_=false;snowImprintCount_=0;}
    worldKey_=worldKey;
    centered_=player&&std::isfinite(player[0])&&std::isfinite(player[1])&&std::isfinite(player[2]);
    if(!enabled||!flaris||!centered_||!worldKey)snowImprintCount_=0;
    if(centered_)memcpy(center_,player,3*sizeof(float));
}
unsigned GrassFX::classify(IDirect3DTexture9 *texture){
    DWORD kind=0,size=4;
    if(SUCCEEDED(texture->GetPrivateData(GrassTag,&kind,&size))&&size==4)return kind<=9?kind:0;
    D3DSURFACE_DESC desc{};
    if(FAILED(texture->GetLevelDesc(0,&desc))||desc.Pool!=D3DPOOL_MANAGED||desc.Usage)return 0;
    UINT bytes=0,rows=desc.Height;
    if(desc.Format==D3DFMT_A8R8G8B8||desc.Format==D3DFMT_X8R8G8B8)bytes=desc.Width*4;
    else if(desc.Format==D3DFMT_A1R5G5B5||desc.Format==D3DFMT_A4R4G4B4||desc.Format==D3DFMT_R5G6B5)bytes=desc.Width*2;
    else if(desc.Format==D3DFMT_DXT1||desc.Format==D3DFMT_DXT3||desc.Format==D3DFMT_DXT5){rows=(desc.Height+3)/4;bytes=(desc.Width+3)/4*(desc.Format==D3DFMT_DXT1?8:16);}
    else return 0;
    if(!hash_)BCryptOpenAlgorithmProvider(&hash_,BCRYPT_SHA256_ALGORITHM,nullptr,0);
    D3DLOCKED_RECT lock{};if(!hash_||FAILED(texture->LockRect(0,&lock,nullptr,D3DLOCK_READONLY)))return 0;
    BCRYPT_HASH_HANDLE h=nullptr;unsigned char digest[32]{};
    bool ok=BCryptCreateHash(hash_,&h,nullptr,0,nullptr,0,0)>=0;
    for(UINT row=0;ok&&row<rows;++row)ok=BCryptHashData(h,(PUCHAR)lock.pBits+row*lock.Pitch,bytes,0)>=0;
    ok=ok&&BCryptFinishHash(h,digest,32,0)>=0;
    if(h)BCryptDestroyHash(h);texture->UnlockRect(0);if(!ok)return 0;
    size_t lo=0,hi=std::size(GrassIdentities);
    while(lo<hi){size_t mid=(lo+hi)/2;if(memcmp(GrassIdentities[mid].hash,digest,32)<0)lo=mid+1;else hi=mid;}
    kind=lo<std::size(GrassIdentities)&&!memcmp(GrassIdentities[lo].hash,digest,32)?GrassIdentities[lo].kind:0;
    if(!kind)for(const auto &leaf:FoliageHashes)if(!memcmp(leaf,digest,32)){kind=5;break;}
    if(!kind)for(const auto &leaf:MaterialIdentities)if(leaf.kind==7&&!memcmp(leaf.hash,digest,32)){kind=5;break;}
    if(!kind)for(const auto &surface:SurfaceIdentities)if(!memcmp(surface.hash,digest,32)){kind=surface.kind==3?7:6;break;}
    // Exactly identified natural soil, rock and sand can receive Flaris snow without growing
    // grass. Paving identities above retain priority over natural materials.
    if(!kind)for(const auto &soil:MaterialIdentities)
        if((soil.kind==2||soil.kind==4||soil.kind==5)&&!memcmp(soil.hash,digest,32)){kind=9;break;}
    texture->SetPrivateData(GrassTag,&kind,4,0);return kind;
}
bool GrassFX::programs(){
    if(frame_.grass&&(frame_.grassStyle>.5f||marshFrame_)){
        if(!modelVS_.p&&FAILED(device_->CreateVertexShader(ShaderGrassModelVS,modelVS_.out())))return false;
        if(!modelPS_.p&&FAILED(device_->CreatePixelShader(ShaderGrassModelPS,modelPS_.out())))return false;
        if(!modelDeclaration_.p){
            const D3DVERTEXELEMENT9 elements[]={
                {0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
                {0,12,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_NORMAL,0},
                {0,24,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,0},
                {0,32,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,1},
                {1,0,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,2},D3DDECL_END()};
            if(FAILED(device_->CreateVertexDeclaration(elements,modelDeclaration_.out())))return false;
        }
    }
    if(!captureVS_.p&&FAILED(device_->CreateVertexShader(ShaderGrassCaptureVS,captureVS_.out())))return false;
    if(!capturePS_.p&&FAILED(device_->CreatePixelShader(ShaderGrassCapturePS,capturePS_.out())))return false;
    if(!frame_.grass)return true;
    if(!bladeVS_.p&&FAILED(device_->CreateVertexShader(ShaderGrassBladeVS,bladeVS_.out())))return false;
    if(frame_.grassGroundTint&&!adaptedBladeVS_.p&&FAILED(device_->CreateVertexShader(ShaderGrassBladeAdaptedVS,adaptedBladeVS_.out())))return false;
    if(!bladePS_.p&&FAILED(device_->CreatePixelShader(ShaderGrassBladePS,bladePS_.out())))return false;
    if(!declaration_.p){
        const D3DVERTEXELEMENT9 elements[]={
            {0,0,D3DDECLTYPE_FLOAT4,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
            {0,16,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,0},
            {0,24,D3DDECLTYPE_FLOAT1,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,1},
            {1,0,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,2},D3DDECL_END()};
        if(FAILED(device_->CreateVertexDeclaration(elements,declaration_.out())))return false;
    }
    return true;
}

bool GrassFX::understoryUnavailable(const Settings &s) const {
    if(!s.hasUnderstory())return false;
    if(plantProgramsFailed_)return true;
    for(size_t i=0;i<plants_.size();++i){
        const auto &species=understory::SpeciesList[i];
        if(s.*species.enabled&&s.*species.frequency>0&&plants_[i].attempted&&!plants_[i].art.p)return true;
    }
    return s.understoryBush && s.understoryBushFrequency>0 && s.understoryBushVarieties &&
           bushVarietiesAttempted_ && !bushVarietyTextures_.back().p;
}

void GrassFX::prepareBushVarieties(IDirect3DTexture9 *baseArt) {
    if(bushVarietiesAttempted_)return;
    bushVarietiesAttempted_=true;
    D3DSURFACE_DESC desc{};
    if(FAILED(baseArt->GetLevelDesc(0,&desc))||desc.Width!=128||desc.Height!=128)return;

    static_assert(std::size(bush_art::Textures)==understory::BushTextureCount);
    decltype(bushVarietyTextures_) staged;
    for(size_t i=0;i<staged.size();++i){
        const auto &dds=bush_art::Textures[i];
        const std::span<const BYTE> bytes(reinterpret_cast<const BYTE *>(dds),sizeof(dds));
        if(!understory::UploadTexture(device_,bytes,staged[i]))return;
    }
    for(size_t i=0;i<staged.size();++i)std::swap(staged[i].p,bushVarietyTextures_[i].p);
}

bool GrassFX::prepareUnderstory(const Settings &s) {
    if(plantProgramsFailed_||!s.hasUnderstory()||plantDirectory_.empty())return false;
    const auto modelDirectory=plantDirectory_+L"Model\\";
    bool ready=false;
    for(size_t i=0;i<plants_.size();++i){
        const auto &species=understory::SpeciesList[i];
        auto &plant=plants_[i];
        if(!(s.*species.enabled)||s.*species.frequency<=0)continue;
        if(!plant.attempted){
            plant.attempted=true;
            const auto model=understory::ReadFile(modelDirectory+species.model,128*1024);
            understory::Mesh mesh;
            if(!understory::ParseMesh(model,species,mesh))continue;
            const auto dds=understory::ReadFile(modelDirectory+L"Texture\\"+species.texture,512*1024);
            std::vector<understory::PlantVertex> vertices;
            vertices.reserve(mesh.vertices.size());
            for(const auto &vertex:mesh.vertices)vertices.push_back({vertex,0});
            auto indices=mesh.indices;
            if(species.enabled==&Settings::understoryBush)understory::AppendRedBerries(mesh,vertices,indices);
            Com<IDirect3DVertexBuffer9> vertexBuffer;
            Com<IDirect3DIndexBuffer9> indexBuffer;
            const UINT vertexBytes=UINT(vertices.size()*sizeof(understory::PlantVertex));
            const UINT indexBytes=UINT(indices.size()*sizeof(WORD));
            if(FAILED(device_->CreateVertexBuffer(vertexBytes,D3DUSAGE_WRITEONLY,0,D3DPOOL_DEFAULT,vertexBuffer.out(),nullptr))||
               FAILED(device_->CreateIndexBuffer(indexBytes,D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_DEFAULT,indexBuffer.out(),nullptr)))continue;
            void *out=nullptr;
            if(FAILED(vertexBuffer->Lock(0,0,&out,0)))continue;
            memcpy(out,vertices.data(),vertexBytes);
            if(FAILED(vertexBuffer->Unlock())||FAILED(indexBuffer->Lock(0,0,&out,0)))continue;
            memcpy(out,indices.data(),indexBytes);
            if(FAILED(indexBuffer->Unlock())||!understory::UploadTexture(device_,dds,plant.art))continue;
            std::swap(vertexBuffer.p,plant.vertices.p);
            std::swap(indexBuffer.p,plant.indices.p);
            plant.vertexCount=UINT(vertices.size());plant.triangles=UINT(mesh.indices.size()/3);
            plant.berryTriangles=UINT((indices.size()-mesh.indices.size())/3);
            plant.motion=std::move(mesh.motion);
            plant.bytes=dds.size()+vertexBytes+indexBytes+plant.motion.size()*sizeof(D3DMATRIX);
        }
        if(plant.art.p&&species.enabled==&Settings::understoryBush&&s.understoryBushVarieties)
            prepareBushVarieties(plant.art);
        ready|=plant.art.p!=nullptr;
    }
    if(!ready)return false;
    if(plantCells_.p)return true;
    const D3DVERTEXELEMENT9 elements[]={
        {0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
        {0,12,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_NORMAL,0},
        {0,24,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,0},
        {0,32,D3DDECLTYPE_FLOAT1,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,1},
        {1,0,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,2},D3DDECL_END()};
    if(FAILED(device_->CreateVertexShader(ShaderUnderstoryVS,plantVS_.out()))||
       FAILED(device_->CreatePixelShader(ShaderUnderstoryPS,plantPS_.out()))||
       FAILED(device_->CreateVertexDeclaration(elements,plantDeclaration_.out()))){
        plantProgramsFailed_=true;return false;
    }
    using namespace understory;
    constexpr int cells=int(Distance/Spacing)+2;
    std::vector<Cell> roots;
    for(int z=-cells;z<=cells;++z)for(int x=-cells;x<=cells;++x)
        if(x*x+z*z<=cells*cells)roots.push_back({float(x),float(z)});
    const UINT bytes=UINT(roots.size()*sizeof(Cell));
    void *out=nullptr;
    if(FAILED(device_->CreateVertexBuffer(bytes,D3DUSAGE_WRITEONLY,0,D3DPOOL_DEFAULT,plantCells_.out(),nullptr))||
       FAILED(plantCells_->Lock(0,0,&out,0))){
        plantProgramsFailed_=true;return false;
    }
    memcpy(out,roots.data(),bytes);
    if(FAILED(plantCells_->Unlock())){plantProgramsFailed_=true;return false;}
    plantCellCount_=UINT(roots.size());
    return true;
}
bool GrassFX::createLeafArt(){
    Com<IDirect3DTexture9> *materials[]={&leafArt_,&winterArt_};
    for(unsigned material=0;material<2;++material){
        if(materials[material]->p)continue;
        Com<IDirect3DTexture9> source,target;
        if(FAILED(device_->CreateTexture(grass_card::Width,grass_card::Height,grass_card::Levels,0,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,source.out(),nullptr))||
           FAILED(device_->CreateTexture(grass_card::Width,grass_card::Height,grass_card::Levels,0,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,target.out(),nullptr)))return false;
        unsigned offset=material*grass_card::TextureBytes;
        for(unsigned level=0,w=grass_card::Width,h=grass_card::Height;level<grass_card::Levels;w=std::max(1u,w/2),h=std::max(1u,h/2),++level){
            D3DLOCKED_RECT lock{};if(FAILED(source->LockRect(level,&lock,nullptr,0)))return false;
            for(unsigned y=0;y<h;++y)memcpy(static_cast<BYTE *>(lock.pBits)+y*lock.Pitch,grass_card::Data+offset+y*w*4,w*4);
            if(FAILED(source->UnlockRect(level)))return false;offset+=w*h*4;
        }
        if(FAILED(device_->UpdateTexture(source,target)))return false;
        std::swap(materials[material]->p,target.p);
    }
    return true;
}
bool GrassFX::prepareMarsh(){
    auto &b=marsh_;
    if(!marshArt_.p){
        const understory::Species species{L"Obj_MaCoPrGr3.o3d",nullptr,"Obj_MaCoPrGr3-01.dds",nullptr,nullptr,0,0,0};
        const auto model=understory::ReadFile(plantDirectory_+L"Model\\"+species.model,128*1024);
        understory::Mesh mesh;
        if(!understory::ParseMesh(model,species,mesh)||!mesh.motion.empty()||
           mesh.vertices.size()!=54||mesh.indices.size()!=132)return false;
        // Connected faces are one folded tuft. Each tuft needs its own
        // terrain anchor so that one dry corner can't plant a whole patch.
        std::vector<WORD> group(mesh.vertices.size());
        for(size_t i=0;i<group.size();++i)group[i]=WORD(i);
        for(size_t i=0;i<mesh.indices.size();i+=3){
            const auto a=group[mesh.indices[i]],c=group[mesh.indices[i+1]],d=group[mesh.indices[i+2]];
            for(auto &id:group)if(id==c||id==d)id=a;
        }
        std::vector<grass_model::Vertex> vertices;
        for(size_t i=0;i<mesh.vertices.size();++i){
            float x=0,z=0,n=0;
            for(size_t j=0;j<mesh.vertices.size();++j)if(group[j]==group[i]){
                const auto &p=mesh.vertices[j].position;
                if(p[1]<.1f){x+=p[0];z+=p[2];++n;}
            }
            if(!n)return false;
            const auto &[p,normal,uv]=mesh.vertices[i];
            // Spread the roots more than the leaves. Shrinking the entire
            // patch uniformly would keep the six tufts in one dense clump.
            // The tallest source vertex is at 1.221. Keep it inside the
            // shared 0.885 model height used for overhead clearance.
            constexpr float spread=.96f,width=.82f,height=.72f;
            x/=n;z/=n;
            const float rootX=x*spread,rootZ=(z-1)*spread;
            vertices.push_back({rootX+(p[0]-x)*width,p[1]*height,rootZ+(p[2]-z)*width,
                                normal[0],normal[1],normal[2],uv[0],1-uv[1],rootX,rootZ});
        }
        const UINT vb=UINT(vertices.size()*sizeof(grass_model::Vertex)),ib=UINT(mesh.indices.size()*sizeof(WORD));
        void *out=nullptr;
        if(FAILED(device_->CreateVertexBuffer(vb,D3DUSAGE_WRITEONLY,0,D3DPOOL_DEFAULT,b.mesh.out(),nullptr))||
           FAILED(device_->CreateIndexBuffer(ib,D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_DEFAULT,b.indices.out(),nullptr))||
           FAILED(b.mesh->Lock(0,0,&out,0)))return false;
        memcpy(out,vertices.data(),vb);
        if(FAILED(b.mesh->Unlock())||FAILED(b.indices->Lock(0,0,&out,0)))return false;
        memcpy(out,mesh.indices.data(),ib);
        if(FAILED(b.indices->Unlock())||!understory::UploadTexture(device_,
            {reinterpret_cast<const BYTE *>(MarshArt),sizeof(MarshArt)},marshArt_))return false;
        b.vertices=UINT(vertices.size());b.triangles=UINT(mesh.indices.size()/3);
    }
    // Keep individual tufts readable even in the continuous parts of a bank.
    const float spacing=std::max(1.38f*frame_.grassWidth/.03f/std::sqrt(frame_.grassDensity),
                                 frame_.grassDistance*.030f);
    if(b.count&&b.spacing==spacing&&b.outer==frame_.grassDistance)return true;
    b.spacing=spacing;b.outer=frame_.grassDistance;
    const int cells=int(std::ceil(b.outer/spacing))+2;
    b.roots.clear();
    for(int z=-cells;z<=cells;++z)for(int x=-cells;x<=cells;++x)
        if(x*x+z*z<=cells*cells)b.roots.push_back({float(x),float(z)});
    b.count=UINT(b.roots.size());
    return SUCCEEDED(device_->CreateVertexBuffer(UINT(b.count*sizeof(Root)),D3DUSAGE_WRITEONLY|D3DUSAGE_DYNAMIC,
                                                0,D3DPOOL_DEFAULT,b.instances.out(),nullptr));
}
bool GrassFX::geometry(){
    const int quality=int(std::round(frame_.grassQuality));
    const int style=int(std::round(frame_.grassStyle));
    const bool simple=style==1;
    if(builtQuality_==quality&&builtStyle_==style&&builtDensity_==frame_.grassDensity&&builtDistance_==frame_.grassDistance&&(!simple||builtModelWidth_==frame_.grassWidth))return true;
    bufferBytes_=0;
    const float distance=frame_.grassDistance;
    const float cuts[]={0,std::min(15.f,distance*.34f),std::min(42.f,distance*.7f),distance};
    const unsigned budgets[]={16000,42000,80000};
    const unsigned modelBudgets[]={600,1500,3500};
    const float weightedArea=simple?3.14159265f*distance*distance:3.14159265f*(cuts[1]*cuts[1]+(cuts[2]*cuts[2]-cuts[1]*cuts[1])*.25f+
        (cuts[3]*cuts[3]-cuts[2]*cuts[2])*.0625f);
    const float nativeSpacing=simple?3.5f*std::clamp(frame_.grassWidth/.03f,.25f,4.f):.28f;
    const float baseSpacing=std::max(nativeSpacing/std::sqrt(frame_.grassDensity),std::sqrt(weightedArea/((simple?modelBudgets[quality]:budgets[quality])*.94f)));
    for(int lod=0;lod<3;++lod){
        auto &b=bands_[lod];b.mesh.out();b.instances.out();b.indices.out();b.count=0;
        const int blades=simple?2:quality==0?4:quality==1?7:10;
        const int segments=lod==2?1:lod==1?2:simple?(quality==2?3:2):quality+2;
        std::vector<BladeVertex> mesh;std::vector<WORD> indices;unsigned seed=0x39c1a265u;
        for(int blade=0;!simple&&blade<blades;++blade){
            const float angle=blade*((simple?3.14159265f:6.2831853f)/blades)+Random(seed)*.3f;
            const float radius=.08f+Random(seed)*.16f,h=.75f+Random(seed)*.5f;
            const WORD first=WORD(mesh.size());
            for(int segment=0;segment<=segments;++segment)for(int side:{-1,1})
                mesh.push_back({float(side),float(segment)/segments,angle,float(blade),radius,float(style),h});
            for(int segment=0;segment<segments;++segment){
                const WORD a=WORD(first+segment*2),c=a+2;
                indices.insert(indices.end(),{a,WORD(a+1),c,c,WORD(a+1),WORD(c+1)});
            }
        }
        if(simple)indices.assign(std::begin(grass_model::Indices),std::end(grass_model::Indices));
        const void *meshData=simple?static_cast<const void*>(grass_model::Vertices):mesh.data();
        const size_t meshBytes=simple?sizeof(grass_model::Vertices):mesh.size()*sizeof(BladeVertex);
        b.inner=cuts[lod];b.outer=cuts[lod+1];b.factor=simple?1.f:float(1<<lod);
        b.spacing=baseSpacing*b.factor;
        const int cells=int(std::ceil(b.outer/b.spacing))+1;
        auto &roots=b.roots;
        roots.clear();
        for(int z=-cells;z<=cells;++z)for(int x=-cells;x<=cells;++x){
            const float r=std::sqrt(float(x*x+z*z))*b.spacing;
            if(r>b.outer+b.spacing*2||r<std::max(0.f,b.inner-b.spacing*2))continue;
            roots.push_back({float(x),float(z)});
        }
        if(roots.empty())continue;
        if(FAILED(device_->CreateVertexBuffer(UINT(meshBytes),D3DUSAGE_WRITEONLY,0,D3DPOOL_DEFAULT,b.mesh.out(),nullptr))||
           FAILED(device_->CreateIndexBuffer(UINT(indices.size()*2),D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_DEFAULT,b.indices.out(),nullptr))||
           FAILED(device_->CreateVertexBuffer(UINT(roots.size()*sizeof(Root)),D3DUSAGE_WRITEONLY|D3DUSAGE_DYNAMIC,0,D3DPOOL_DEFAULT,b.instances.out(),nullptr)))return false;
        void *data=nullptr;
        if(FAILED(b.mesh->Lock(0,0,&data,0)))return false;memcpy(data,meshData,meshBytes);b.mesh->Unlock();
        if(FAILED(b.indices->Lock(0,0,&data,0)))return false;memcpy(data,indices.data(),indices.size()*2);b.indices->Unlock();
        b.vertices=simple?UINT(std::size(grass_model::Vertices)):UINT(mesh.size());b.triangles=UINT(indices.size()/3);b.count=UINT(roots.size());
        bufferBytes_+=meshBytes+indices.size()*2+roots.size()*sizeof(Root);
    }
    builtQuality_=quality;builtStyle_=style;builtDensity_=frame_.grassDensity;builtDistance_=frame_.grassDistance;builtModelWidth_=frame_.grassWidth;return true;
}
bool GrassFX::snowAllowed(const Settings &s) const {
    return s.snowDrifts&&(flaris_||uint32_t(worldKey_)==understory::AzriaWorldId);
}

bool GrassFX::prepareSnow() {
    const unsigned segments=flaris_?96u:16u,stride=segments+1;
    if(snow_.count&&snowSegments_==segments)return true;
    const D3DVERTEXELEMENT9 elements[]={
        {0,0,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
        {1,0,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,2},D3DDECL_END()};
    if(FAILED(device_->CreateVertexShader(ShaderSnowDriftVS,snowVS_.out()))||
       FAILED(device_->CreatePixelShader(ShaderSnowDriftPS,snowPS_.out()))||
       FAILED(device_->CreateVertexDeclaration(elements,snowDeclaration_.out())))return false;

    std::vector<Cell> patch(stride*stride);
    std::vector<WORD> indices(segments*segments*6);
    for(unsigned z=0;z<stride;++z)for(unsigned x=0;x<stride;++x)
        patch[z*stride+x]={(2.f*x/segments-1)*1.15f,(2.f*z/segments-1)*1.15f};
    for(unsigned z=0;z<segments;++z)for(unsigned x=0;x<segments;++x){
        const WORD a=WORD(z*stride+x),b=a+1,c=a+stride,d=c+1;
        const WORD quad[]={a,c,b,b,c,d};
        std::copy(std::begin(quad),std::end(quad),indices.begin()+6*(z*segments+x));
    }
    constexpr int cells=int(std::max(SnowDistance/FlarisSnowSpacing,42.f/SnowSpacing))+2;
    std::vector<Cell> roots;
    for(int z=-cells;z<=cells;++z)for(int x=-cells;x<=cells;++x)
        if(x*x+z*z<=cells*cells)roots.push_back({float(x),float(z)});
    const UINT instanceBytes=UINT(roots.size()*sizeof(Cell));
    Band buffers;
    const UINT patchBytes=UINT(patch.size()*sizeof(Cell)),indexBytes=UINT(indices.size()*sizeof(WORD));
    if(FAILED(device_->CreateVertexBuffer(patchBytes,D3DUSAGE_WRITEONLY,0,D3DPOOL_DEFAULT,buffers.mesh.out(),nullptr))||
       FAILED(device_->CreateIndexBuffer(indexBytes,D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_DEFAULT,buffers.indices.out(),nullptr))||
       FAILED(device_->CreateVertexBuffer(instanceBytes,D3DUSAGE_WRITEONLY,0,D3DPOOL_DEFAULT,buffers.instances.out(),nullptr)))return false;
    auto upload=[](auto *buffer,const void *src,UINT size){
        void *data=nullptr;
        if(FAILED(buffer->Lock(0,0,&data,0)))return false;
        memcpy(data,src,size);
        return SUCCEEDED(buffer->Unlock());
    };
    if(!upload(buffers.mesh.p,patch.data(),patchBytes)||!upload(buffers.indices.p,indices.data(),indexBytes)||
       !upload(buffers.instances.p,roots.data(),instanceBytes))return false;
    std::swap(snow_.mesh.p,buffers.mesh.p);
    std::swap(snow_.indices.p,buffers.indices.p);
    std::swap(snow_.instances.p,buffers.instances.p);
    snow_.vertices=UINT(patch.size());
    snow_.triangles=UINT(indices.size()/3);
    snow_.count=UINT(roots.size());
    snowSegments_=segments;
    return true;
}

void GrassFX::updateSnowImprints(uint64_t now){
    if(!flaris_||!centered_){snowImprintCount_=0;return;}
    auto distance=[&](const SnowImprint &p){const float x=p.x-center_[0],z=p.z-center_[2];return x*x+z*z;};
    if(snowImprintCount_&&distance(snowImprints_[0])>144.f)snowImprintCount_=0;
    if(!snowImprintCount_){snowAnchor_={center_[0],center_[2],center_[1],now};snowImprintCount_=1;}
    unsigned retained=1;
    for(unsigned i=1;i<snowImprintCount_;++i)
        if(now-snowImprints_[i].stamp<SnowImprintLifetime&&distance(snowImprints_[i])<(SnowDistance+SnowExtent)*(SnowDistance+SnowExtent))snowImprints_[retained++]=snowImprints_[i];
    snowImprintCount_=retained;
    if(distance(snowAnchor_)>.75f*.75f){
        for(unsigned i=std::min(snowImprintCount_,SnowImprintCapacity-1);i>1;--i)snowImprints_[i]=snowImprints_[i-1];
        snowImprints_[1]=snowAnchor_;snowImprints_[1].stamp=now;
        snowImprintCount_=std::min(SnowImprintCapacity,snowImprintCount_+1);
        snowAnchor_={center_[0],center_[2],center_[1],now};
    }
    snowImprints_[0]={center_[0],center_[2],center_[1],now};
}

bool GrassFX::initialize(const Settings &s){
    if(failed_||!supported())return false;
    VertexProcessing hardware(device_);
    frame_=s;
    if(!s.snowDrifts){snowImprintCount_=0;snowPressureSurface_.out();snowPressure_.out();}
    frame_.grassGroundTint=(s.grassGroundTint&&s.grassStyle<.5f)||
                           (flaris_&&((s.grassSnow&&(winter_||s.winterGround))||snowAllowed(s)));
    understoryFrame_=uint32_t(worldKey_)!=understory::AzriaWorldId&&
                    !(flaris_&&s.winterGround)&&prepareUnderstory(s);
    if(snowAllowed(s)&&!snowFailed_){
        snowFrame_=prepareSnow();
        snowFailed_=!snowFrame_;
    }
    if(!s.grass&&!understoryFrame_&&!snowFrame_)return false;
    if(FAILED(device_->GetTransform(D3DTS_VIEW,&view_))||FAILED(device_->GetTransform(D3DTS_PROJECTION,&projection_))||
        std::abs(projection_._34-1)>.001f||std::abs(projection_._44)>.001f||
        FAILED(device_->GetViewport(&viewport_))||FAILED(device_->GetRenderTarget(0,worldTarget_.out()))||
        FAILED(device_->GetDepthStencilSurface(worldDepth_.out()))||!worldDepth_.p)return false;
    for(int axis=0;axis<3;++axis)eye_[axis]=-view_._41*view_.m[axis][0]-view_._42*view_.m[axis][1]-view_._43*view_.m[axis][2];
    eye_[3]=1;
    if(!centered_)memcpy(center_,eye_,sizeof(center_));
    device_->GetRenderState(D3DRS_SRGBWRITEENABLE,&worldSrgb_);
    const int quality=int(std::round(s.grassQuality));
    const unsigned resolution=!s.grass||quality==1?512:quality==0?256:1024;
    if(!ground_.p||resolution!=resolution_){
        groundSurface_.out();ground_.out();contactSurface_.out();contacts_.out();resolution_=resolution;
        if(FAILED(device_->CreateTexture(resolution,resolution,1,D3DUSAGE_RENDERTARGET,D3DFMT_A32B32G32R32F,D3DPOOL_DEFAULT,ground_.out(),nullptr))||
           FAILED(ground_->GetSurfaceLevel(0,groundSurface_.out()))){failed_=true;return false;}
        if(FAILED(device_->CreateTexture(resolution,resolution,1,D3DUSAGE_RENDERTARGET,D3DFMT_R32F,D3DPOOL_DEFAULT,contacts_.out(),nullptr))||
           FAILED(contacts_->GetSurfaceLevel(0,contactSurface_.out()))){failed_=true;return false;}
    }
    waterField_=marshFrame_=false;
    if(wetlands::landscape(uint32_t(worldKey_))&&centered_&&!plantDirectory_.empty()&&
       center_[0]>=0&&center_[2]>=0&&center_[0]<15360&&center_[2]<15360){
        wetlands_.update(device_,plantDirectory_,uint32_t(worldKey_),center_[0],center_[2]);
        const float reach=std::max(s.grassDistance,understory::Distance)+4;
        waterField_=wetlands_.texture.p&&wetlands_.water.nearby(center_[0],center_[2],reach);
        if(waterField_&&s.grass&&wetlands_.banks.nearby(center_[0],center_[2],reach)&&!winter_&&!marshFailed_){
            marshFrame_=prepareMarsh();
            marshFailed_=!marshFrame_;
        }
    }
    if(!programs()||(s.grass&&((s.grassStyle>.5f&&!createLeafArt())||!geometry()))){failed_=true;return false;}
    map_[2]=std::max({s.grass?s.grassDistance:0.f,understoryFrame_?understory::Distance:0.f,
                      snowFrame_?(flaris_?SnowDistance+SnowExtent:76.f):0.f})+2;
    map_[3]=1.f/resolution_;
    const float texel=2*map_[2]/resolution_;
    map_[0]=std::floor(center_[0]/texel)*texel;map_[1]=std::floor(center_[2]/texel)*texel;
    DWORD value=0;device_->GetRenderState(D3DRS_AMBIENT,&value);Color(value,ambient_);
    memcpy(plantAmbient_,ambient_,sizeof(plantAmbient_));
    for(int axis=0;axis<3;++axis)ambient_[axis]=std::max(.12f,ambient_[axis]);
    memset(sunColor_,0,sizeof(sunColor_));sunDirection_[0]=0;sunDirection_[1]=1;sunDirection_[2]=0;
    for(DWORD light=0;light<8;++light){BOOL enabled=FALSE;D3DLIGHT9 data{};
        if(SUCCEEDED(device_->GetLightEnable(light,&enabled))&&enabled&&SUCCEEDED(device_->GetLight(light,&data))&&data.Type==D3DLIGHT_DIRECTIONAL){
            sunDirection_[0]=-data.Direction.x;sunDirection_[1]=-data.Direction.y;sunDirection_[2]=-data.Direction.z;
            memcpy(sunColor_,&data.Diffuse,sizeof(sunColor_));
            plantAmbient_[0]+=data.Ambient.r;
            plantAmbient_[1]+=data.Ambient.g;
            plantAmbient_[2]+=data.Ambient.b;
            break;
        }
    }
    memcpy(groundAmbient_,plantAmbient_,sizeof(groundAmbient_));
    for(int axis=0;axis<3;++axis)plantAmbient_[axis]=std::max(.12f,plantAmbient_[axis]);
    DWORD fog=0,mode=0,table=0,range=0;
    device_->GetRenderState(D3DRS_FOGENABLE,&fog);device_->GetRenderState(D3DRS_FOGVERTEXMODE,&mode);
    device_->GetRenderState(D3DRS_FOGTABLEMODE,&table);device_->GetRenderState(D3DRS_RANGEFOGENABLE,&range);
    fog_[0]=fog?float(table?table:mode)*(range&&!table?-1.f:1.f):0;
    const D3DRENDERSTATETYPE keys[]={D3DRS_FOGDENSITY,D3DRS_FOGSTART,D3DRS_FOGEND};
    for(int i=0;i<3;++i){device_->GetRenderState(keys[i],&value);memcpy(fog_+i+1,&value,4);}
    device_->GetRenderState(D3DRS_FOGCOLOR,&value);Color(value,fogColor_);
    initialized_=true;return true;
}
void GrassFX::capture(const Settings &s,DrawCall draw,SurfaceDraw geometry,bool water){
    const performance::EffectReads::Input inputState(device_);
    if(flaris_&&s.flarisSummer)winter_=false;
    if(!enabled_||failed_||!s.enabled||dormant(s)||(rendered_&&(!snowFrame_||snowRendered_||snowFailed_)))return;
    const bool snow=snowAllowed(s)&&!snowFailed_;
    if(!s.grass&&!snow&&(!s.hasUnderstory()||uint32_t(worldKey_)==understory::AzriaWorldId))return;
    DWORD fvf=0,z=0,write=0,blend=0,src=0,dst=0;
    if(FAILED(inputState.GetFVF(&fvf))||(water?fvf!=0x152:(fvf!=0x212&&fvf!=0x112)))return;
    D3DMATRIX world{};inputState.GetTransform(D3DTS_WORLD,&world);
    Com<IDirect3DVertexShader9> vs;Com<IDirect3DPixelShader9> ps;
    inputState.GetVertexShader(vs.out());inputState.GetPixelShader(ps.out());if(vs.p||ps.p)return;
    inputState.GetRenderState(D3DRS_ZENABLE,&z);inputState.GetRenderState(D3DRS_ZWRITEENABLE,&write);
    inputState.GetRenderState(D3DRS_ALPHABLENDENABLE,&blend);
    inputState.GetRenderState(D3DRS_SRCBLEND,&src);inputState.GetRenderState(D3DRS_DESTBLEND,&dst);
    if(!z||(water&&(!blend||write))||(blend&&(src!=D3DBLEND_SRCALPHA||dst!=D3DBLEND_INVSRCALPHA)))return;
    DWORD clip=0;inputState.GetRenderState(D3DRS_CLIPPLANEENABLE,&clip);if(clip)return;
    Com<IDirect3DBaseTexture9> art;device_->GetTexture(0,art.out());
    if(!art.p||art->GetType()!=D3DRTYPE_TEXTURE)return;
    const unsigned kind=water?0:classify(static_cast<IDirect3DTexture9 *>(art.p));
    // Terrain clouds can use the same FVF and blend stages as land layers.
    // Their geometry, like that of vegetation cards, does not replace soil.
    if(kind==2||kind==5||kind==8)return;
    if(kind==4&&!(flaris_&&s.flarisSummer))winter_=true;
    // Terrain paving participates in the same layer blend as soil. A later lawn
    // must be able to cover it. Separate paving meshes still block by height.
    const bool terrainPaving=kind==6&&fvf==0x212;
    const bool paving=kind==7||(kind==6&&!terrainPaving);
    // Unknown opaque native terrain bases still supply height for snow. This
    // excludes translated/rotated objects, blended decals and known paving.
    const auto identity=Identity();
    const bool nativeBase=kind==0&&fvf==0x212&&!blend&&write&&
        std::equal(&world.m[0][0],&world.m[0][0]+16,&identity.m[0][0]);
    const bool snowSoil=(kind==9||nativeBase)&&flaris_&&snow&&fvf==0x212;
    const bool ground=kind==1||kind==3||(kind==4&&(s.grassSnow||snow))||snowSoil;
    const bool prop=water||paving||(fvf==0x112&&!ground);
    // A faded object or projected decal isn't a persistent obstacle. Its
    // visible pixels still occlude the blades through the native scene depth.
    if(prop&&!water&&!paving&&(!write||blend))return;
    // Exact ground atlases are opaque. A preceding cutout leaf can leave the
    // native alpha-test enabled; it must not disable the next terrain receiver.
    if(!write&&!blend&&!prop)return;
    // Paving can be submitted before the first eligible receiver. Its mask
    // is independent of the grass terrain pass and must survive that order.
    if(!initialized_&&(!(ground||paving)||!initialize(s)))return;
    D3DMATRIX view{},projection{};
    if(FAILED(inputState.GetTransform(D3DTS_VIEW,&view))||FAILED(inputState.GetTransform(D3DTS_PROJECTION,&projection))||
       !terrain_capture::compatible(view,projection,view_,projection_))return;
    terrain_capture::alignWorld(world,view,view_);
    Com<IDirect3DVertexBuffer9> source;UINT offset=0,stride=0;
    if(geometry.primitives){
        device_->GetStreamSource(0,source.out(),&offset,&stride);
        const int64_t first=geometry.indexed?int64_t(geometry.baseVertex)+geometry.minVertex:geometry.first;
        // Distant props already occlude grass via native depth. Only trim
        // their contact footprints. Water, paths and snow keep full coverage.
        const float close[]={map_[0],map_[1],std::min(map_[2],20.f)};
        const bool local=fastContacts_ && prop && !water && !paving && !snow && !understoryFrame_;
        if((fvf==0x212||(fvf==0x112&&prop))&&source.p&&
           grass_bounds::outside(source,offset,stride,first,geometry.vertices,world,local?close:map_))return;
    }
    if(pending_.size()>=commands_.size())flush();
    auto release=[](Command *c){c->clear();};
    std::unique_ptr<Command,decltype(release)> command(&commands_[pending_.size()],release);
    command->draw=geometry;command->fvf=fvf;
    command->blend=blend&&(!prop||(paving&&fvf==0x212));command->prop=prop;
    command->contactMode=water?4.f:prop?(kind==7?3.f:kind==6?2.f:1.f):terrainPaving?-1.f:0.f;
    command->matrices[0]=world;
    bool blendMap=false;
    if(command->blend&&!terrain_capture::coverage(device_,blendMap))return;
    for(DWORD stage=0;stage<2;++stage){
        if(water||(stage==1&&!blendMap)){command->matrices[stage+1]=Identity();continue;}
        DWORD coordinate=0,flags=0;device_->GetTextureStageState(stage,D3DTSS_TEXCOORDINDEX,&coordinate);
        device_->GetTextureStageState(stage,D3DTSS_TEXTURETRANSFORMFLAGS,&flags);
        if((stage==0&&coordinate!=0)||(stage==1&&command->blend&&coordinate!=1)||
            (flags!=D3DTTFF_DISABLE&&flags!=D3DTTFF_COUNT2))return;
        if(flags)inputState.GetTransform(D3DTRANSFORMSTATETYPE(D3DTS_TEXTURE0+stage),&command->matrices[stage+1]);
        else command->matrices[stage+1]=Identity();
    }
    command->material[0]=snowSoil?3.f:kind==3?2.f:kind==1?1.f:kind==4&&ground?-1.f:0.f;command->material[1]=blendMap?1.f:0.f;
    command->material[2]=-1;
    if(command->blend){command->material[2]=1;
        if(!blendMap){DWORD lighting=0;inputState.GetRenderState(D3DRS_LIGHTING,&lighting);
            if(lighting){D3DMATERIAL9 material{};device_->GetMaterial(&material);command->material[2]=material.Diffuse.a;}}}
    command->art.p=art.p;art->AddRef();if(blendMap)device_->GetTexture(1,command->blendMap.out());
    if(blendMap&&!command->blendMap.p)return;
    // The map pass sets its own filtering, mip selection and color space.
    // Only the native address modes affect sampling of the art and optional blend map.
    if(!water)for(DWORD stage=0;stage<(blendMap?2u:1u);++stage)
        for(unsigned i=0;i<std::size(AddressModes);++i)
            device_->GetSamplerState(stage,AddressModes[i],&command->address[stage][i]);
    started_|=ground;
    command->vertices.p=source.p;source.p=nullptr;command->offset=offset;command->stride=stride;
    if(geometry.primitives&&command->vertices.p&&(!geometry.indexed||SUCCEEDED(device_->GetIndices(command->indices.out())))){
        pending_.push_back(command.release());return;
    }
    flush();VertexProcessing hardware(device_);StateGuard guard(device_);StreamFrequencies frequencies(device_);if(!guard.valid())return;guard.isolateTargets();if(!target())return;
    performance::EffectReplay bindings(device_,false);
    apply(*command,bindings);if(FAILED(draw())){failed_=true;return;}
    if(command->blend&&command->material[0]!=0){apply(*command,bindings,true);if(FAILED(draw()))failed_=true;}
}
bool GrassFX::target(bool contacts){
    device_->SetStreamSourceFreq(0,1);device_->SetStreamSourceFreq(1,1);
    device_->SetTexture(D3DVERTEXTEXTURESAMPLER0,nullptr);
    device_->SetTexture(D3DVERTEXTEXTURESAMPLER1,nullptr);
    device_->SetTexture(1,nullptr);
    if(FAILED(device_->SetRenderTarget(0,contacts?contactSurface_:groundSurface_)))return false;
    contactTarget_=contacts;
    D3DVIEWPORT9 viewport{0,0,resolution_,resolution_,0,1};device_->SetViewport(&viewport);
    auto &clear=contacts?contactClear_:clear_;
    if(clear){if(FAILED(device_->Clear(0,nullptr,D3DCLEAR_TARGET,0,1,0)))return false;clear=false;}
    device_->SetVertexShader(captureVS_);device_->SetPixelShader(capturePS_);
    device_->SetVertexShaderConstantF(12,map_,1);
    const float groundTint[]={frame_.grassGroundTint?1.f:0.f,0,0,0};
    device_->SetPixelShaderConstantF(3,groundTint,1);
    const float field[]={float(wetlands_.x),float(wetlands_.z),
        waterField_?1.f/(wetlands::Side*wetlands::CellSize):0.f,marshFrame_?1.f:0.f};
    device_->SetPixelShaderConstantF(4,field,1);
    if(waterField_){
        device_->SetTexture(2,wetlands_.texture);
        for(auto key:{D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER})device_->SetSamplerState(2,key,D3DTEXF_POINT);
        device_->SetSamplerState(2,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
        device_->SetSamplerState(2,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
        device_->SetSamplerState(2,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
        device_->SetSamplerState(2,D3DSAMP_SRGBTEXTURE,FALSE);
        device_->SetSamplerState(2,D3DSAMP_MAXMIPLEVEL,0);
    }
    for(auto key:{D3DRS_ZENABLE,D3DRS_ZWRITEENABLE,D3DRS_ALPHATESTENABLE,D3DRS_FOGENABLE,D3DRS_STENCILENABLE,
        D3DRS_SCISSORTESTENABLE,D3DRS_SRGBWRITEENABLE,D3DRS_CLIPPLANEENABLE,D3DRS_SEPARATEALPHABLENDENABLE})device_->SetRenderState(key,FALSE);
    device_->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);device_->SetRenderState(D3DRS_FILLMODE,D3DFILL_SOLID);
    device_->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);device_->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
    device_->SetRenderState(D3DRS_BLENDOP,D3DBLENDOP_ADD);device_->SetRenderState(D3DRS_MULTISAMPLEMASK,0xffffffff);
    for(int i=0;i<8;++i)device_->SetRenderState(D3DRENDERSTATETYPE(D3DRS_WRAP0+i),0);
    return true;
}
void GrassFX::apply(const Command &c,performance::EffectReplay &bindings,bool heightOnly){
    if(c.prop!=contactTarget_){
        bindings.invalidate();
        if(!target(c.prop)){failed_=true;return;}
    }
    bindings.SetFVF(c.fvf);bindings.SetTexture(0,c.art);bindings.SetTexture(1,c.blendMap);
    bindings.SetVertexShaderConstantF(0,&c.matrices[0].m[0][0],12);
    float material[]={c.material[0],c.material[1],c.material[2],!c.blend||heightOnly?1.f:0.f};
    device_->SetPixelShaderConstantF(0,material,1);
    const float contact[]={c.contactMode,center_[1],0,0};device_->SetPixelShaderConstantF(1,contact,1);
    bindings.SetRenderState(D3DRS_ALPHABLENDENABLE,c.prop||(c.blend&&!heightOnly));
    bindings.SetRenderState(D3DRS_BLENDOP,c.prop?D3DBLENDOP_MAX:D3DBLENDOP_ADD);
    bindings.SetRenderState(D3DRS_SRCBLEND,c.prop?D3DBLEND_ONE:D3DBLEND_SRCALPHA);
    bindings.SetRenderState(D3DRS_DESTBLEND,c.prop?D3DBLEND_ONE:D3DBLEND_INVSRCALPHA);
    // Coverage blends by opacity. Slope must come from the same surface as
    // height: blending it against a clear texel makes a flat lawn appear steep.
    // Unknown road layers can erase coverage without replacing that surface.
    const DWORD receiver=D3DCOLORWRITEENABLE_RED|D3DCOLORWRITEENABLE_BLUE|D3DCOLORWRITEENABLE_ALPHA;
    bindings.SetRenderState(D3DRS_COLORWRITEENABLE,c.prop?D3DCOLORWRITEENABLE_RED:
        c.material[0]==0?D3DCOLORWRITEENABLE_GREEN:
        !c.blend?receiver|D3DCOLORWRITEENABLE_GREEN:heightOnly?receiver:D3DCOLORWRITEENABLE_GREEN);
    if(c.contactMode>3.5f){
        device_->SetPixelShaderConstantF(2,map_,1);
        bindings.SetTexture(1,ground_);
        for(auto key:{D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER})bindings.SetSamplerState(1,key,D3DTEXF_POINT);
        bindings.SetSamplerState(1,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
        bindings.SetSamplerState(1,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
        bindings.SetSamplerState(1,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
        bindings.SetSamplerState(1,D3DSAMP_SRGBTEXTURE,FALSE);
        bindings.SetSamplerState(1,D3DSAMP_MAXMIPLEVEL,0);
        return;
    }
    // Both the artist RGB and terrain blend mask use the fixed world-map
    // footprint. Inheriting camera-selected mip limits on the mask can erase
    // whole patches even though the ground texture itself samples consistently.
    for(DWORD stage=0;stage<(c.material[1]>.5f?2u:1u);++stage){
        for(unsigned i=0;i<std::size(AddressModes);++i)
            bindings.SetSamplerState(stage,AddressModes[i],c.address[stage][i]);
        bindings.SetSamplerState(stage,D3DSAMP_SRGBTEXTURE,FALSE);
        bindings.SetSamplerState(stage,D3DSAMP_MAXMIPLEVEL,0);bindings.SetSamplerState(stage,D3DSAMP_MIPMAPLODBIAS,0);
        bindings.SetSamplerState(stage,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);bindings.SetSamplerState(stage,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
        bindings.SetSamplerState(stage,D3DSAMP_MIPFILTER,D3DTEXF_LINEAR);bindings.SetSamplerState(stage,D3DSAMP_MAXANISOTROPY,1);
    }
}
void GrassFX::replay(const Command &c,performance::EffectReplay &bindings){
    bindings.SetStreamSource(0,c.vertices,c.offset,c.stride);bindings.SetIndices(c.indices);
    auto draw=[&](){return c.draw.indexed?device_->DrawIndexedPrimitive(c.draw.type,c.draw.baseVertex,c.draw.minVertex,c.draw.vertices,c.draw.first,c.draw.primitives):
        device_->DrawPrimitive(c.draw.type,c.draw.first,c.draw.primitives);};
    apply(c,bindings);if(FAILED(draw()))failed_=true;
    if(c.blend&&c.material[0]!=0){apply(c,bindings,true);if(FAILED(draw()))failed_=true;}
}
void GrassFX::flush(){
    if(pending_.empty())return;
    performance::effectStats.grass+=DWORD(pending_.size());
    VertexProcessing hardware(device_);StateGuard guard(device_);StreamFrequencies frequencies(device_);
    if(guard.valid()){
        guard.isolateTargets();
        performance::EffectReplay bindings(device_);
        if(target())for(const auto &command:pending_)replay(*command,bindings);
        else failed_=true;
    }
    else failed_=true;
    for(auto *c:pending_)c->clear();pending_.clear();
}
bool GrassFX::replacesNativeCard(const Settings &s){
    if(!s.grass||!enabled_||!started_||failed_||(winter_&&!s.grassSnow))return false;
    Com<IDirect3DBaseTexture9> art;
    if(FAILED(device_->GetTexture(0,art.out()))||!art.p||art->GetType()!=D3DRTYPE_TEXTURE||
       classify(static_cast<IDirect3DTexture9 *>(art.p))!=2)return false;
    D3DMATRIX view{},projection{};
    return SUCCEEDED(device_->GetTransform(D3DTS_VIEW,&view))&&SUCCEEDED(device_->GetTransform(D3DTS_PROJECTION,&projection))&&
        !memcmp(&view,&view_,sizeof(view))&&!memcmp(&projection,&projection_,sizeof(projection));
}
void GrassFX::beforeTranslucency(const Settings &s,bool ownScene){
    const performance::EffectReads::Input inputState(device_);
    if(!awaitingTranslucency()||!s.hasGroundCover())return;
    DWORD blend=0,z=0,fvf=0;
    inputState.GetRenderState(D3DRS_ALPHABLENDENABLE,&blend);
    inputState.GetRenderState(D3DRS_ZENABLE,&z);
    if(!blend||!z||FAILED(inputState.GetFVF(&fvf))||!fvf||fvf==0x212||fvf==0x152||
       (fvf&D3DFVF_POSITION_MASK)==D3DFVF_XYZRHW)return;
    Com<IDirect3DBaseTexture9> art;device_->GetTexture(0,art.out());
    const unsigned kind=art.p&&art->GetType()==D3DRTYPE_TEXTURE?
        classify(static_cast<IDirect3DTexture9 *>(art.p)):0;
    if(kind==1||kind==3||kind==4||kind==6||kind==7||kind==8||kind==9)return;
    D3DMATRIX view{},projection{};
    if(FAILED(inputState.GetTransform(D3DTS_VIEW,&view))||FAILED(inputState.GetTransform(D3DTS_PROJECTION,&projection))||
       memcmp(&view,&view_,sizeof(view))||memcmp(&projection,&projection_,sizeof(projection)))return;
    // Leaves can appear among opaque scenery. Defer snow until the first
    // effect draw, after the ground and solid contact receivers are captured.
    draw(s,ownScene,kind!=2&&kind!=5);
}
bool GrassFX::drawBeforeEffect(const Settings &s,bool ownScene){
    if(rendered_)return true;
    if(!started_||failed_||!s.hasGroundVegetation())return false;
    D3DMATRIX view{},projection{};
    if(FAILED(device_->GetTransform(D3DTS_VIEW,&view))||FAILED(device_->GetTransform(D3DTS_PROJECTION,&projection))||
       memcmp(&view,&view_,sizeof(view))||memcmp(&projection,&projection_,sizeof(projection)))return false;
    draw(s,ownScene,false);
    return rendered_;
}

bool GrassFX::drawUnderstory(float (&p)[17][4]) {
    device_->SetVertexDeclaration(plantDeclaration_);
    device_->SetVertexShader(plantVS_);
    device_->SetPixelShader(plantPS_);
    device_->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    auto plantSampler=[&](DWORD slot){
        for(auto key:{D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER,D3DSAMP_MIPFILTER})
            device_->SetSamplerState(slot,key,D3DTEXF_LINEAR);
        device_->SetSamplerState(slot,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP);
        device_->SetSamplerState(slot,D3DSAMP_ADDRESSV,D3DTADDRESS_WRAP);
        device_->SetSamplerState(slot,D3DSAMP_MAXMIPLEVEL,0);
        device_->SetSamplerState(slot,D3DSAMP_MIPMAPLODBIAS,0);
        device_->SetSamplerState(slot,D3DSAMP_SRGBTEXTURE,FALSE);
    };
    plantSampler(2);
    const bool useVarieties=frame_.understoryBush&&frame_.understoryBushFrequency>0&&
                            frame_.understoryBushVarieties&&bushVarietyTextures_.back().p;
    if(useVarieties){
        for(DWORD i=0;i<bushVarietyTextures_.size();++i){
            plantSampler(3+i);
            device_->SetTexture(3+i,bushVarietyTextures_[i]);
        }
        device_->SetPixelShaderConstantF(9,p[9],2);
        device_->SetPixelShaderConstantF(26,plantAmbient_,1);
    }
    using namespace understory;
    p[15][1]=std::floor(center_[0]/Spacing);
    p[15][2]=std::floor(center_[2]/Spacing);
    device_->SetVertexShaderConstantF(0,p[0],17);
    device_->SetVertexShaderConstantF(17,center_,1);
    device_->SetVertexShaderConstantF(26,plantAmbient_,1);
    float grid[]={Spacing,Distance,float(uint32_t(worldKey_)%997)*.263f,0};
    device_->SetStreamSource(1,plantCells_,0,sizeof(Cell));
    device_->SetStreamSourceFreq(0,D3DSTREAMSOURCE_INDEXEDDATA|plantCellCount_);
    device_->SetStreamSourceFreq(1,D3DSTREAMSOURCE_INSTANCEDATA|1);
    const auto identity=Identity();
    const uint64_t tick=GetTickCount64();
    for(size_t i=0;i<plants_.size();++i){
        const auto &species=SpeciesList[i];
        const auto &plant=plants_[i];
        const float frequency=frame_.*species.frequency;
        if(!plant.art.p||!(frame_.*species.enabled)||frequency<=0)continue;
        const float params[]={species.probability*(frequency*.01f),species.minScale,species.maxScale,
                             79.1f*float(i+1)};
        device_->SetVertexShaderConstantF(24,params,1);
        const bool bush=species.enabled==&Settings::understoryBush;
        const bool varyBush=bush&&useVarieties;
        grid[3]=float(bush)+float(varyBush);
        device_->SetVertexShaderConstantF(25,grid,1);
        auto motion=identity;
        if(plant.motion.size()>1){
            const float frame=float(tick%((plant.motion.size()-1)*1000))*0.03f;
            const auto a=size_t(frame)%(plant.motion.size()-1);
            const float mix=frame-std::floor(frame);
            for(unsigned row=0;row<4;++row)for(unsigned col=0;col<4;++col)
                motion.m[row][col]=std::lerp(plant.motion[a].m[row][col],plant.motion[a+1].m[row][col],mix);
        }
        device_->SetVertexShaderConstantF(20,motion.m[0],4);
        device_->SetTexture(2,plant.art);
        device_->SetStreamSource(0,plant.vertices,0,sizeof(understory::PlantVertex));
        device_->SetIndices(plant.indices);
        const UINT triangles=plant.triangles+(varyBush?plant.berryTriangles:0);
        if(FAILED(device_->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,plant.vertexCount,0,triangles)))return false;
    }
    return true;
}

bool GrassFX::drawSnowPressure(){
    if(!flaris_||!snowImprintCount_)return true;
    if(!snowPressurePS_.p&&FAILED(device_->CreatePixelShader(ShaderSnowPressurePS,snowPressurePS_.out())))return false;
    if(!snowPressure_.p){
        if(FAILED(device_->CreateTexture(SnowPressureResolution,SnowPressureResolution,1,D3DUSAGE_RENDERTARGET,
                D3DFMT_R32F,D3DPOOL_DEFAULT,snowPressure_.out(),nullptr))||
           FAILED(snowPressure_->GetSurfaceLevel(0,snowPressureSurface_.out())))return false;
    }
    StateGuard guard(device_);StreamFrequencies frequencies(device_);if(!guard.valid())return false;
    guard.isolateTargets();
    device_->SetTexture(D3DVERTEXTEXTURESAMPLER2,nullptr);
    if(FAILED(device_->SetRenderTarget(0,snowPressureSurface_))||FAILED(device_->SetDepthStencilSurface(nullptr)))return false;
    const D3DVIEWPORT9 viewport{0,0,SnowPressureResolution,SnowPressureResolution,0,1};device_->SetViewport(&viewport);
    if(FAILED(device_->Clear(0,nullptr,D3DCLEAR_TARGET,0,1,0)))return false;
    device_->SetVertexShader(nullptr);device_->SetPixelShader(snowPressurePS_);
    device_->SetFVF(D3DFVF_XYZRHW|D3DFVF_TEX1);device_->SetStreamSourceFreq(0,1);device_->SetStreamSourceFreq(1,1);
    device_->SetTextureStageState(0,D3DTSS_TEXCOORDINDEX,0);
    device_->SetTextureStageState(0,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_DISABLE);
    device_->SetTexture(0,ground_);
    for(auto state:{D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER})device_->SetSamplerState(0,state,D3DTEXF_POINT);
    device_->SetSamplerState(0,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
    device_->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);device_->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
    device_->SetSamplerState(0,D3DSAMP_SRGBTEXTURE,FALSE);
    for(auto state:{D3DRS_ZENABLE,D3DRS_ZWRITEENABLE,D3DRS_ALPHATESTENABLE,D3DRS_FOGENABLE,D3DRS_STENCILENABLE,
                   D3DRS_SCISSORTESTENABLE,D3DRS_SRGBWRITEENABLE,D3DRS_CLIPPLANEENABLE,D3DRS_SEPARATEALPHABLENDENABLE})device_->SetRenderState(state,FALSE);
    device_->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);device_->SetRenderState(D3DRS_FILLMODE,D3DFILL_SOLID);
    device_->SetRenderState(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_RED);
    device_->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);device_->SetRenderState(D3DRS_BLENDOP,D3DBLENDOP_MAX);
    device_->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_ONE);device_->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_ONE);
    device_->SetRenderState(D3DRS_MULTISAMPLEMASK,0xffffffff);
    for(int i=0;i<8;++i)device_->SetRenderState(D3DRENDERSTATETYPE(D3DRS_WRAP0+i),0);
    const float field[]={map_[0],map_[1],map_[2],1/(SnowImprintRadius*SnowImprintRadius)};
    device_->SetPixelShaderConstantF(2,field,1);
    const uint64_t now=GetTickCount64();
    auto strength=[&](unsigned i){const float age=std::clamp(float(now-snowImprints_[i].stamp)-6000.f,0.f,4000.f)/4000.f;
        return i?1-age*age*(3-2*age):1.f;};
    struct Vertex{float x,y,z,w,u,v;};
    auto vertex=[&](float x,float z){return Vertex{(.5f+(x-map_[0])/(2*map_[2]))*SnowPressureResolution-.5f,
        (.5f-(z-map_[1])/(2*map_[2]))*SnowPressureResolution-.5f,0,1,x,z};};
    for(unsigned i=0;i<snowImprintCount_;++i){
        const unsigned j=std::min(i+1,snowImprintCount_-1);
        const auto &a=snowImprints_[i],&b=snowImprints_[j];
        const float ends[]={a.x,a.z,b.x,b.z},marks[]={a.y,b.y,strength(i),strength(j)};
        device_->SetPixelShaderConstantF(0,ends,1);device_->SetPixelShaderConstantF(1,marks,1);
        const float left=std::min(a.x,b.x)-SnowImprintRadius,right=std::max(a.x,b.x)+SnowImprintRadius;
        const float front=std::max(a.z,b.z)+SnowImprintRadius,back=std::min(a.z,b.z)-SnowImprintRadius;
        const Vertex quad[]={vertex(left,front),vertex(right,front),vertex(left,back),vertex(right,back)};
        if(FAILED(device_->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(Vertex))))return false;
    }
    return true;
}

bool GrassFX::drawSnow(const float (&p)[17][4]) {
    updateSnowImprints(GetTickCount64());
    if(!drawSnowPressure())return false;
    device_->SetVertexDeclaration(snowDeclaration_);
    device_->SetVertexShader(snowVS_);
    device_->SetPixelShader(snowPS_);
    const float distance=flaris_?SnowDistance:42.f;
    const float spacing=flaris_?FlarisSnowSpacing:SnowSpacing;
    const float grid[]={spacing,distance,std::floor(center_[0]/spacing),std::floor(center_[2]/spacing)};
    device_->SetVertexShaderConstantF(0,p[0],17);
    device_->SetVertexShaderConstantF(17,center_,1);
    device_->SetVertexShaderConstantF(27,grid,1);
    const float pressure[]={map_[0],map_[1],map_[2],flaris_&&snowImprintCount_?.92f:0.f};
    device_->SetVertexShaderConstantF(30,pressure,1);
    device_->SetTexture(D3DVERTEXTEXTURESAMPLER2,snowPressure_);
    for(auto state:{D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER})device_->SetSamplerState(D3DVERTEXTEXTURESAMPLER2,state,D3DTEXF_POINT);
    device_->SetSamplerState(D3DVERTEXTEXTURESAMPLER2,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
    device_->SetSamplerState(D3DVERTEXTEXTURESAMPLER2,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
    device_->SetSamplerState(D3DVERTEXTEXTURESAMPLER2,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
    device_->SetSamplerState(D3DVERTEXTEXTURESAMPLER2,D3DSAMP_SRGBTEXTURE,FALSE);
    device_->SetPixelShaderConstantF(5,p[5],1);
    device_->SetPixelShaderConstantF(9,sunDirection_,1);
    device_->SetPixelShaderConstantF(10,sunColor_,1);
    device_->SetPixelShaderConstantF(29,groundAmbient_,1);
    device_->SetPixelShaderConstantF(17,center_,1);
    device_->SetTexture(1,contacts_);
    for(auto state:{D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER})device_->SetSamplerState(1,state,D3DTEXF_POINT);
    device_->SetSamplerState(1,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
    device_->SetSamplerState(1,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
    device_->SetSamplerState(1,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
    device_->SetSamplerState(1,D3DSAMP_MAXMIPLEVEL,0);
    device_->SetSamplerState(1,D3DSAMP_MIPMAPLODBIAS,0);
    device_->SetSamplerState(1,D3DSAMP_SRGBTEXTURE,FALSE);
    device_->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    device_->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
    device_->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE,FALSE);
    device_->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
    device_->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
    device_->SetRenderState(D3DRS_BLENDOP,D3DBLENDOP_ADD);
    device_->SetStreamSource(0,snow_.mesh,0,sizeof(Cell));
    device_->SetStreamSource(1,snow_.instances,0,sizeof(Cell));
    device_->SetIndices(snow_.indices);
    device_->SetStreamSourceFreq(0,D3DSTREAMSOURCE_INDEXEDDATA|snow_.count);
    device_->SetStreamSourceFreq(1,D3DSTREAMSOURCE_INSTANCEDATA|1);
    return SUCCEEDED(device_->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,snow_.vertices,0,snow_.triangles));
}

// Record visible grass fragments in the same depth-tested draw as the scene
// color. DX9 multisampled targets need a separate depth-equal pass.
bool GrassFX::bindCoverage(){
    D3DSURFACE_DESC desc{};
    if(FAILED(worldTarget_->GetDesc(&desc)))return false;
    if(!coverageSurface_.p||coverageDesc_.Width!=desc.Width||coverageDesc_.Height!=desc.Height||
       coverageDesc_.MultiSampleType!=desc.MultiSampleType||coverageDesc_.MultiSampleQuality!=desc.MultiSampleQuality){
        D3DCAPS9 caps{};
        if(FAILED(device_->GetDeviceCaps(&caps))||caps.NumSimultaneousRTs<2||
           !(caps.PrimitiveMiscCaps&D3DPMISCCAPS_MRTPOSTPIXELSHADERBLENDING))return false;
        coverageMS_.out();coverageSurface_.out();coverage_.out();
        if(FAILED(device_->CreateTexture(desc.Width,desc.Height,1,D3DUSAGE_RENDERTARGET,D3DFMT_A8R8G8B8,
                                         D3DPOOL_DEFAULT,coverage_.out(),nullptr))||
           FAILED(coverage_->GetSurfaceLevel(0,coverageSurface_.out())))return false;
        if(desc.MultiSampleType!=D3DMULTISAMPLE_NONE&&
           FAILED(device_->CreateRenderTarget(desc.Width,desc.Height,D3DFMT_A8R8G8B8,desc.MultiSampleType,
                                               desc.MultiSampleQuality,FALSE,coverageMS_.out(),nullptr))){
            coverageSurface_.out();coverage_.out();return false;
        }
        coverageDesc_=desc;
    }
    auto *surface=coverageMS_.p ? coverageMS_.p : coverageSurface_.p;
    if(FAILED(device_->ColorFill(surface,nullptr,0)))return false;
    if(coverageMS_.p)return true;
    if(FAILED(device_->SetRenderTarget(1,surface)))return false;
    device_->SetRenderState(D3DRS_COLORWRITEENABLE1,7);
    return true;
}
void GrassFX::draw(const Settings &s,bool ownScene,bool final){
    if(!s.snowDrifts){snowImprintCount_=0;snowPressureSurface_.out();snowPressure_.out();}
    const bool dense=!rendered_&&frame_.grass&&(!winter_||frame_.grassSnow);
    const bool plants=!rendered_&&understoryFrame_;
    // Wait for late water and scenery contacts, even when vegetation had to draw early.
    const bool snow=final&&snowFrame_&&!snowRendered_&&!snowFailed_;
    if(!enabled_||!s.enabled||!started_||failed_||(!dense&&!plants&&!snow))return;
    if(ownScene&&FAILED(device_->BeginScene()))return;
#ifdef FENB_DIAGNOSTICS
    if(probe_)probe(*probe_,false);
#endif
    {
        flush();VertexProcessing hardware(device_);StateGuard guard(device_);StreamFrequencies frequencies(device_);
        if(guard.valid()&&!failed_&&!clear_){
            if(contactClear_&&!target(true))failed_=true;
            guard.isolateTargets();device_->SetRenderTarget(0,worldTarget_);device_->SetDepthStencilSurface(worldDepth_);device_->SetViewport(&viewport_);
            const bool simple=dense&&frame_.grassStyle>.5f;
            if(dense){
                device_->SetVertexDeclaration(simple?modelDeclaration_.p:declaration_.p);
                device_->SetVertexShader(simple?modelVS_.p:frame_.grassGroundTint?adaptedBladeVS_.p:bladeVS_.p);
                device_->SetPixelShader(simple?modelPS_.p:bladePS_.p);
                // World up dotted with the view ray at VPOS. Evaluate once per pixel
                // without adding interpolators to the SM3 terrain-tinted vertex shader.
                const float x=view_._21/projection_._11, y=view_._22/projection_._22;
                const float dx=2*x/viewport_.Width, dy=-2*y/viewport_.Height;
                const float horizon[]={dx,dy,view_._23-x*(1+projection_._31)+y*(1-projection_._32)
                    +dx*(.5f-viewport_.X)+dy*(.5f-viewport_.Y),0};
                device_->SetPixelShaderConstantF(31,horizon,1);
            }
            device_->SetTexture(0,ground_);
            device_->SetTexture(D3DVERTEXTEXTURESAMPLER0,ground_);
            device_->SetTexture(D3DVERTEXTEXTURESAMPLER1,contacts_);
            if(simple||marshFrame_){
                device_->SetTexture(2,leafArt_);
                device_->SetTexture(3,winterArt_);
                for(DWORD sampler:{2u,3u}){
                    for(auto key:{D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER,D3DSAMP_MIPFILTER})device_->SetSamplerState(sampler,key,D3DTEXF_LINEAR);
                    device_->SetSamplerState(sampler,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
                    device_->SetSamplerState(sampler,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
                    device_->SetSamplerState(sampler,D3DSAMP_MAXMIPLEVEL,0);
                    device_->SetSamplerState(sampler,D3DSAMP_MIPMAPLODBIAS,0);
                    device_->SetSamplerState(sampler,D3DSAMP_SRGBTEXTURE,FALSE);
                }
            }
            for(DWORD slot:{DWORD(0),DWORD(D3DVERTEXTEXTURESAMPLER0),DWORD(D3DVERTEXTEXTURESAMPLER1)}){
                for(auto key:{D3DSAMP_MINFILTER,D3DSAMP_MAGFILTER,D3DSAMP_MIPFILTER})device_->SetSamplerState(slot,key,key==D3DSAMP_MIPFILTER?D3DTEXF_NONE:D3DTEXF_POINT);
                device_->SetSamplerState(slot,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);device_->SetSamplerState(slot,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
                device_->SetSamplerState(slot,D3DSAMP_MAXMIPLEVEL,0);device_->SetSamplerState(slot,D3DSAMP_MIPMAPLODBIAS,0);device_->SetSamplerState(slot,D3DSAMP_SRGBTEXTURE,FALSE);
            }
            device_->SetRenderState(D3DRS_ZENABLE,TRUE);device_->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
            device_->SetRenderState(D3DRS_ZFUNC,D3DCMP_LESSEQUAL);device_->SetRenderState(D3DRS_CULLMODE,simple?D3DCULL_CCW:D3DCULL_NONE);
            for(auto key:{D3DRS_ALPHABLENDENABLE,D3DRS_ALPHATESTENABLE,D3DRS_FOGENABLE,D3DRS_STENCILENABLE,
                D3DRS_SCISSORTESTENABLE,D3DRS_SRGBWRITEENABLE,D3DRS_CLIPPLANEENABLE})device_->SetRenderState(key,FALSE);
            device_->SetRenderState(D3DRS_COLORWRITEENABLE,15);device_->SetRenderState(D3DRS_FILLMODE,D3DFILL_SOLID);
            device_->SetRenderState(D3DRS_SRGBWRITEENABLE,worldSrgb_);
            device_->SetRenderState(D3DRS_DEPTHBIAS,0);device_->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS,0);
            device_->SetRenderState(D3DRS_MULTISAMPLEMASK,0xffffffff);
            for(int i=0;i<8;++i)device_->SetRenderState(D3DRENDERSTATETYPE(D3DRS_WRAP0+i),0);
            float p[17][4]{};const auto vp=Multiply(view_,projection_);memcpy(p,&vp,sizeof(vp));
            memcpy(p[4],eye_,16);memcpy(p[5],map_,16);p[5][3]=float(resolution_);
            p[6][0]=frame_.grassHeight;p[6][1]=frame_.grassWidth;p[6][2]=frame_.grassVariation;p[6][3]=std::cos(frame_.grassSlope*.0174532925f);
            const float angle=frame_.grassWindDirection*.0174532925f;
            p[8][0]=std::cos(angle);p[8][1]=std::sin(angle);p[8][2]=frame_.grassWind;p[8][3]=frame_.grassWind>0&&frame_.grassWindSpeed>0?float(GetTickCount64()%3600000)*.001f:0;
            memcpy(p[9],sunDirection_,16);memcpy(p[10],sunColor_,16);
            const bool winterLight=frame_.grassSnow&&(winter_||(flaris_&&frame_.winterGround));
            memcpy(p[11],winterLight?groundAmbient_:ambient_,16);
            p[12][0]=frame_.grassBrightness;p[12][1]=frame_.grassSaturation;p[12][2]=frame_.grassDryness;p[12][3]=frame_.grassShading;
            memcpy(p[13],fog_,16);memcpy(p[14],fogColor_,16);p[15][0]=frame_.grassWindSpeed;
            const bool flarisSnow=flaris_&&(winter_||frame_.winterGround);
            p[15][3]=frame_.grassSnow?(flarisSnow?3.f:winter_?2.f:1.f):0.f;
            const float groundControl[]={frame_.grassGroundTint?1.f:0.f,flaris_?1.f:0.f,0,0};
            device_->SetVertexShaderConstantF(28,groundControl,1);
            device_->SetPixelShaderConstantF(28,groundControl,1);
            device_->SetVertexShaderConstantF(29,groundAmbient_,1);
            device_->SetPixelShaderConstantF(14,fogColor_,1);
            const float card[]={frame_.grassBrightness,frame_.grassSaturation,frame_.grassDryness,frame_.grassStyle};
            device_->SetPixelShaderConstantF(19,card,1);
            for(int axis=0;axis<3;++axis)p[16][axis]=view_.m[axis][2];
            // Keep depth for downstream effects and later foliage. Blend only
            // the coverage of thin edges, with an explicit destination alpha.
            device_->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
            device_->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
            device_->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
            device_->SetRenderState(D3DRS_BLENDOP,D3DBLENDOP_ADD);
            device_->SetRenderState(D3DRS_COLORWRITEENABLE,7);
            const bool localLight=localLightingEnabled_&&s.localLighting&&s.localStrength>0;
            bool mask=dense&&(s.fog||localLight||s.shadowsActive()||(s.ssao&&s.aoGrassStrength!=s.aoStrength))&&bindCoverage();
            const GrassView frustum(view_,projection_);
            if(dense)for(size_t index=0;index<bands_.size()+size_t(marshFrame_);++index){
                const bool marsh=index==bands_.size();
                auto &b=marsh?marsh_:bands_[index];
                if(!b.count)continue;
                if(marsh){
                    const float control[]={groundControl[0],groundControl[1],1,0};
                    device_->SetVertexShaderConstantF(28,control,1);
                    device_->SetPixelShaderConstantF(28,control,1);
                    device_->SetVertexDeclaration(modelDeclaration_);
                    device_->SetVertexShader(modelVS_);
                    device_->SetPixelShader(modelPS_);
                    device_->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
                    device_->SetTexture(2,marshArt_);
                    device_->SetTexture(3,marshArt_);
                    // This texture depicts an entire tuft on each narrow face.
                    // Counter the wide meadow atlas filter to retain fine tips.
                    for(DWORD slot:{2u,3u})device_->SetSamplerState(slot,D3DSAMP_MIPMAPLODBIAS,std::bit_cast<DWORD>(-.85f));
                }
                p[7][0]=b.spacing;p[7][1]=b.inner;p[7][2]=b.outer;p[7][3]=std::max(b.spacing*2,b.outer*frame_.grassFade);
                p[15][1]=std::floor(center_[0]/b.spacing);p[15][2]=std::floor(center_[2]/b.spacing);
                // Include random root jitter, the rotated model or spreading
                // blades, and maximum wind displacement, even on steep slopes.
                const float padding=(simple||marsh) ?
                    (marsh?.80f:.26f)*b.spacing+2.86f*frame_.grassWidth/.03f+
                    (marsh?.86f:.68f)*frame_.grassHeight*frame_.grassWind :
                    2.85f*b.spacing/b.factor+frame_.grassHeight*(2.1f+1.9f*frame_.grassWind)+
                    2*frame_.grassWidth*std::max(1.f,(b.outer+std::hypot(eye_[0]-center_[0],eye_[2]-center_[2]))/40);
                void *data=nullptr;
                if(FAILED(b.instances->Lock(0,0,&data,D3DLOCK_DISCARD))){failed_=true;break;}
                auto *visible=static_cast<Root *>(data);
                b.visible=0;
                for(const auto &root:b.roots){
                    const float x=(root.x+p[15][1])*b.spacing;
                    const float z=(root.z+p[15][2])*b.spacing;
                    if(frustum.includes(x-eye_[0],z-eye_[2],padding+.05f)&&(!marsh||wetlands::grows(x,z)))
                        visible[b.visible++]=root;
                }
                if(FAILED(b.instances->Unlock())){failed_=true;break;}
                if(!b.visible)continue;
                device_->SetVertexShaderConstantF(0,p[0],17);
                device_->SetVertexShaderConstantF(17,center_,1);
                const float lod[]={b.factor,b.spacing/b.factor,frame_.grassDistance,frame_.grassFade};
                device_->SetVertexShaderConstantF(18,lod,1);
                device_->SetStreamSource(0,b.mesh,0,(simple||marsh)?sizeof(grass_model::Vertex):sizeof(BladeVertex));device_->SetStreamSource(1,b.instances,0,sizeof(Root));device_->SetIndices(b.indices);
                device_->SetStreamSourceFreq(0,D3DSTREAMSOURCE_INDEXEDDATA|b.visible);device_->SetStreamSourceFreq(1,D3DSTREAMSOURCE_INSTANCEDATA|1);
                if(FAILED(device_->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,b.vertices,0,b.triangles)))failed_=true;
                if(mask&&coverageMS_.p){
                    // MRT with MSAA can silently discard the color draw on DX9.
                    // Reuse this band's exact instance stream before DISCARD.
                    mask=SUCCEEDED(device_->SetRenderTarget(0,coverageMS_));
                    if(!mask)continue;
                    const float maskOnly[]={-1,0,0,frame_.grassStyle};
                    device_->SetViewport(&viewport_);
                    device_->SetPixelShaderConstantF(19,maskOnly,1);
                    device_->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
                    device_->SetRenderState(D3DRS_ZFUNC,D3DCMP_EQUAL);
                    mask=SUCCEEDED(device_->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,b.vertices,0,b.triangles));
                    device_->SetRenderTarget(0,worldTarget_);
                    device_->SetViewport(&viewport_);
                    device_->SetRenderState(D3DRS_ZFUNC,D3DCMP_LESSEQUAL);
                    device_->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
                    device_->SetPixelShaderConstantF(19,card,1);
                }
            }
            if(mask){
                if(!coverageMS_.p)device_->SetRenderTarget(1,nullptr);
                coverageReady_=!failed_&&(!coverageMS_.p||SUCCEEDED(device_->StretchRect(
                    coverageMS_,nullptr,coverageSurface_,nullptr,D3DTEXF_NONE)));
            }
            device_->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
            device_->SetRenderState(D3DRS_COLORWRITEENABLE,15);
            if(plants&&!failed_&&!drawUnderstory(p))plantProgramsFailed_=true;
            if(snow&&!failed_){
                snowRendered_=drawSnow(p);
                snowFailed_=!snowRendered_;
            }
            if((dense||plants)&&!failed_)rendered_=true;
        }
    }
#ifdef FENB_DIAGNOSTICS
    if(probe_)probe(*probe_,true);
#endif
    if(ownScene)device_->EndScene();
}
#ifdef FENB_DIAGNOSTICS
void GrassFX::probe(PipelineProbe &probe,bool after){
    const unsigned status=(started_?1u:0u)|(failed_?2u:0u)|(winter_?4u:0u)|
                          (centered_?8u:0u)|(enabled_?16u:0u);
    probe.grass(ground_,contacts_,map_,center_,resolution_,status,after);
}
#endif
