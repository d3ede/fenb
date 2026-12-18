#pragma once
#include "common.hpp"
#include "format.hpp"
#include "scene_tags.hpp"
#include "native_refinement.hpp"
#include <memory>
#include <mutex>
#include <optional>

namespace tape {
// This header is compiled only into the explicit lab target. Mirror client
// uploads as they happen, never try to read a WRITEONLY allocation back.
struct Upload;
inline std::mutex guard;
inline std::unordered_map<void*,Upload*> uploads;
inline size_t shadowBytes=0;
inline unsigned serial=0;
struct Upload {
    void* key=nullptr;
    BYTE* source=nullptr;
    std::vector<BYTE> data;
    UINT first=0, size=0, generation=0, dirty0=UINT_MAX, dirty1=0;
    ~Upload(){
        if(!key)return;
        std::lock_guard lock(guard);
        uploads.erase(key);
        shadowBytes-=data.size();
    }
    template<class T> void lock(T* object, UINT offset, UINT length, void* pointer, DWORD flags) noexcept {
        source=nullptr;
        if(!pointer || flags&D3DLOCK_READONLY)return;
        try {
            if(!key){
                using Desc=std::conditional_t<std::is_same_v<T,IDirect3DVertexBuffer9>,D3DVERTEXBUFFER_DESC,D3DINDEXBUFFER_DESC>;
                Desc desc{};
                if(FAILED(object->GetDesc(&desc))||!desc.Size||desc.Size>(16u<<20))return;
                std::lock_guard lock(guard);
                if(shadowBytes+desc.Size>(128u<<20))return;
                data.resize(desc.Size);
                uploads[object]=this;
                key=object;generation=++serial;
                shadowBytes+=data.size();
            }
            if(offset>=data.size()||length>data.size()-offset)return;
            first=offset;size=length?length:UINT(data.size())-offset;
            source=static_cast<BYTE*>(pointer);
        } catch(...) { source=nullptr; }
    }
    void commit() noexcept {
        if(!source)return;
        std::lock_guard lock(guard);
        memcpy(data.data()+first,source,size);
        dirty0=std::min(dirty0,first);dirty1=std::max(dirty1,first+size);
        source=nullptr;
    }
};
template<class T> struct Ref {
    T* p=nullptr;
    ~Ref(){if(p)p->Release();}
    T* operator->()const{return p;}
    T** out(){return &p;}
};
struct Asset { DWORD id=0, gen=0, stamp=0; };
struct Recorder {
    FILE* file=nullptr;
    Header info;
    IDirect3DDevice9* device=nullptr;
    std::unordered_map<void*,Asset> ids;
    std::vector<IUnknown*> retained;
    DWORD lastCheck=0, next=0, count=0, interval=0;
    DWORD frameBones=0,bones=0;
    bool running=false, hud=false, world=false, failed=false;
    // Resolve beside the game even if a launcher selects another CWD.
    wchar_t root[MAX_PATH]{},request[MAX_PATH]{},temp[MAX_PATH]{},output[MAX_PATH]{},statusFile[MAX_PATH]{};
    bool paths() noexcept {
        if(request[0])return true;
        HMODULE module=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(this),&module))return false;
        auto len=GetModuleFileNameW(module,root,MAX_PATH);
        if(!len||len>=MAX_PATH)return false;
        auto filePart=wcsrchr(root,L'\\');
        if(!filePart)return false;
        *filePart=0;
        auto folder=wcsrchr(root,L'\\');
        if(folder&&!_wcsicmp(folder+1,L"mods"))*folder=0;
        if(wcslen(root)+26>=MAX_PATH)return false;
        swprintf_s(temp,L"%s\\FENB-scene.tmp",root);
        swprintf_s(output,L"%s\\FENB-scene.bin",root);
        swprintf_s(statusFile,L"%s\\FENB-scene.status",root);
        swprintf_s(request,L"%s\\FENB-record.once",root);
        return true;
    }
    D3DCOLOR color=0xff000000;
    float depth=1;
    DWORD stencil=0, clearFlags=0;
    struct Value { DWORD len=0; BYTE bytes[128]{}; };
    std::unordered_map<DWORD,Value> values;
    std::array<BYTE,65536> io;
    std::vector<BYTE> scratch;
    void write(const void* ptr,DWORD bytes) {
        if(failed||!bytes)return;
        if(bytes>limit-info.bytes){failed=true;info.bounded=1;return;}
        if(fwrite(ptr,1,bytes,file)!=bytes)failed=true;
        info.bytes+=bytes;
    }
    void emit(Packet cmd,const void* ptr=nullptr) {
        write(&cmd,sizeof(cmd));
        if(cmd.size)write(ptr,cmd.size);
        DWORD pad=0;write(&pad,align4(cmd.size)-cmd.size);
    }
#include "inputs.inc"
    void close(bool abort=false) noexcept {
        if(!file)return;
        lab::captureInputs=running=inputs=false;
        try{native_refinement::request(this,false);}catch(...){abort=true;}
        modelIds.clear();
        if(!abort && !failed && info.frames && info.draws && !fseek(file,0,SEEK_SET)){
            if(fwrite(&info,1,sizeof(info),file)!=sizeof(info))abort=true;
        }else abort=true;
        if(fclose(file))abort=true;
        file=nullptr;
        if(!abort && !MoveFileW(temp,output))abort=true;
        if(abort)DeleteFileW(temp);
        FILE* status=nullptr;
        if(!_wfopen_s(&status,statusFile,L"wb")){
            fprintf(status,"%s frames=%lu draws=%lu resources=%lu missing=%lu skipped=%lu bytes=%lu limit=%lu inputs=%u unseen=%u models=%u poses=%lu\n",
                abort?"aborted":"complete",info.frames,info.draws,info.assets,info.missing,info.skipped,info.bytes,info.bounded,writes,unseen,scopes,bones);
            fclose(status);
        }
        for(auto p:retained)p->Release();
        retained.clear();ids.clear();values.clear();device=nullptr;
        std::vector<BYTE>().swap(scratch);
    }
    void present(IDirect3DDevice9* d,bool effects) noexcept {
        const DWORD now=GetTickCount();
        if(paths())lab::session.boundary(d,root,effects,running,info.frames+1);
        if(file){
            if(device!=d)return;
            if(running) {
                if(!failed){if(scope)emit({Model});emit({End});}
                lab::captureInputs=running=inputs=false;
                ++info.frames;
                if(info.bytes>limit*3/4)info.bounded=1;
                if(failed||info.bounded||info.frames>=count){close();return;}
                next=now+interval;
            }
            if(effects){close(true);return;}
            if(int(now-next)<0)return;
        }else{
            if(effects || (lastCheck && now-lastCheck<300))return;
            lastCheck=now;
            if(!paths()||GetFileAttributesW(request)==INVALID_FILE_ATTRIBUTES ||
               GetFileAttributesW(output)!=INVALID_FILE_ATTRIBUTES)return;
            Ref<IDirect3DSurface9> back;
            D3DSURFACE_DESC desc{};
            if(FAILED(d->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.out()))||FAILED(back->GetDesc(&desc)))return;
            ULARGE_INTEGER available{};
            if(!GetDiskFreeSpaceExW(root,&available,nullptr,nullptr)||available.QuadPart<(768ull<<20))return;
            FILE* trigger=nullptr;
            if(_wfopen_s(&trigger,request,L"rb"))return;
            unsigned n=6,ms=1800;
            fscanf_s(trigger,"%u%u",&n,&ms);fclose(trigger);
            count=std::clamp(n,1u,10u);interval=std::clamp(ms,250u,5000u);
            if(_wfopen_s(&file,temp,L"wbx"))return;
            if(!DeleteFileW(request)){close(true);return;}
            setvbuf(file,reinterpret_cast<char*>(io.data()),_IOFBF,io.size());
            device=d;info={};info.width=desc.Width;info.height=desc.Height;
            info.format=2;
            failed=false;bones=writes=unseen=scopes=0;write(&info,sizeof(info));
            try{native_refinement::request(this,true);}catch(...){close(true);return;}
        }
        frameBones=0;
        lab::captureInputs=running=true;scope=0;inputs=hud=world=hadVS=hadPS=false;values.clear();
        emit({Frame,0,info.frames,now});
        emit({Clear,0,clearFlags|D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,color,std::bit_cast<DWORD>(depth),stencil});
    }
    bool mainTarget(IDirect3DDevice9* d) {
        Ref<IDirect3DSurface9> a,b;
        return SUCCEEDED(d->GetRenderTarget(0,a.out())) &&
               SUCCEEDED(d->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,b.out())) && a.p==b.p;
    }
    void clear(IDirect3DDevice9* d,DWORD n,const D3DRECT*,DWORD flags,DWORD c,float z,DWORD s) noexcept {
        if(!running||device!=d||hud||!mainTarget(d))return;
        if(n){++info.missing;return;}
        if(flags&D3DCLEAR_TARGET)color=c;
        if(flags&D3DCLEAR_ZBUFFER)depth=z;
        if(flags&D3DCLEAR_STENCIL)stencil=s;
        clearFlags=flags;emit({Clear,0,flags,color,std::bit_cast<DWORD>(z),s});
    }
    DWORD mesh(IDirect3DResource9* resource,bool index) {
        if(!resource)return 0;
        std::lock_guard lock(guard);
        auto it=uploads.find(resource);
        if(it==uploads.end()){++info.missing;return 0;}
        auto& m=*it->second;
        auto& asset=ids[resource];
        if(!asset.id||asset.gen!=m.generation){
            DWORD fmt=0, pool=0, usage=0;
            if(index){
                D3DINDEXBUFFER_DESC desc{};
                if(FAILED(static_cast<IDirect3DIndexBuffer9*>(resource)->GetDesc(&desc)))return 0;
                fmt=desc.Format;
            }else{
                D3DVERTEXBUFFER_DESC desc{};
                if(FAILED(static_cast<IDirect3DVertexBuffer9*>(resource)->GetDesc(&desc)))return 0;
                fmt=desc.FVF;
                // Mesh.d was reserved. Zero still denotes an older tape.
                pool=1+DWORD(desc.Pool);
                usage=desc.Usage;
            }
            asset={++info.assets,m.generation};
            emit({Mesh,DWORD(m.data.size()),asset.id,fmt,DWORD(index),pool,usage},m.data.data());
        }else if(m.dirty1>m.dirty0){
            emit({Patch,m.dirty1-m.dirty0,asset.id,m.dirty0},m.data.data()+m.dirty0);
        }
        m.dirty0=UINT_MAX;m.dirty1=0;
        return asset.id;
    }
    template<class T> DWORD program(T* obj,Op op) {
        if(!obj)return 0;
        auto& asset=ids[obj];
        if(asset.id)return asset.id;
        UINT n=0;
        if constexpr(std::is_same_v<T,IDirect3DVertexDeclaration9>){
            if(FAILED(obj->GetDeclaration(nullptr,&n))||!n||n>65)return 0;
            scratch.resize(n*sizeof(D3DVERTEXELEMENT9));
            if(FAILED(obj->GetDeclaration(reinterpret_cast<D3DVERTEXELEMENT9*>(scratch.data()),&n)))return 0;
        }else{
            if(FAILED(obj->GetFunction(nullptr,&n))||!n||n>65536)return 0;
            scratch.resize(n);
            if(FAILED(obj->GetFunction(scratch.data(),&n)))return 0;
        }
        retained.push_back(obj);obj->AddRef();
        asset.id=++info.assets;
        emit({op,DWORD(scratch.size()),asset.id},scratch.data());
        return asset.id;
    }

    DWORD texture(IDirect3DBaseTexture9* base) {
        if(!base)return 0;
        auto& asset=ids[base];
        if(asset.id && asset.stamp==info.frames+1)return asset.id;
        if(base->GetType()!=D3DRTYPE_TEXTURE){++info.missing;return 0;}
        auto t=static_cast<IDirect3DTexture9*>(base);
        D3DSURFACE_DESC desc{};
        if(FAILED(t->GetLevelDesc(0,&desc)))return 0;
        const bool update=desc.Usage&(D3DUSAGE_RENDERTARGET|D3DUSAGE_DYNAMIC);
        if(asset.id&&!update)return asset.id;
        if(!asset.id){
            retained.push_back(t);t->AddRef();
            asset.id=++info.assets;
            DWORD tags[6]{};
            const GUID* names[]={&GrassTag,&EmitterTag,&MaterialTag,&SfxTag,&TreeTag,&GlowTag};
            for(UINT i=0;i<6;i++) {
                DWORD size=4;
                if(FAILED(t->GetPrivateData(*names[i],&tags[i],&size))||size!=4)tags[i]=0;
            }
            emit({Texture,sizeof(tags),asset.id,desc.Width,desc.Height,DWORD(desc.Format),t->GetLevelCount()},tags);
        }
        asset.stamp=info.frames+1;
        for(UINT level=0;level<t->GetLevelCount()&&!failed;level++){
            Ref<IDirect3DSurface9> src,copy;
            DWORD bytes,rows;
            if(FAILED(t->GetSurfaceLevel(level,src.out()))||FAILED(src->GetDesc(&desc))||
               !pitch(desc.Format,desc.Width,desc.Height,bytes,rows)||uint64_t(bytes)*rows>(64u<<20)){
                ++info.missing;break;
            }
            scratch.resize(bytes*rows);
            auto surface=src.p;
            if(desc.Usage&D3DUSAGE_RENDERTARGET){
                if(FAILED(device->CreateOffscreenPlainSurface(desc.Width,desc.Height,desc.Format,D3DPOOL_SYSTEMMEM,copy.out(),nullptr))||
                   FAILED(device->GetRenderTargetData(src.p,copy.p))){++info.missing;break;}
                surface=copy.p;
            }
            D3DLOCKED_RECT r{};
            if(FAILED(surface->LockRect(&r,nullptr,D3DLOCK_READONLY))){++info.missing;break;}
            if(r.Pitch<int(bytes)||!r.pBits){surface->UnlockRect();++info.missing;break;}
            for(DWORD y=0;y<rows;y++)memcpy(scratch.data()+y*bytes,static_cast<BYTE*>(r.pBits)+size_t(y)*r.Pitch,bytes);
            surface->UnlockRect();
            emit({Level,DWORD(scratch.size()),asset.id,level,bytes,rows},scratch.data());
        }
        return asset.id;
    }
    template<class T> void state(Op op,DWORD a,DWORD b,const T& v) {
        static_assert(sizeof(T)<=128);
        auto& old=values[(DWORD(op)<<24)|(a<<8)|b];
        if(old.len&&memcmp(&v,old.bytes,sizeof(T))==0)return;
        old.len=sizeof(T);memcpy(old.bytes,&v,sizeof(T));
        emit({op,sizeof(T),a,b},&v);
    }
    struct Constants {
        float vs[256][4],ps[224][4];
        int vi[16][4],pi[16][4];
        BOOL vb[16],pb[16];
    } previous{};
    bool hadVS=false,hadPS=false;
    template<class T,size_t N> void constants(Op op,T (&src)[N],T (&old)[N],bool force){
        if(!force&&!memcmp(src,old,sizeof(src)))return;
        for(UINT i=0;i<N;){
            if(!force&&!memcmp(&src[i],&old[i],sizeof(T))){++i;continue;}
            const UINT start=i++;
            while(i<N&&(force||memcmp(&src[i],&old[i],sizeof(T))))++i;
            DWORD bytes=(i-start)*sizeof(T);
            memcpy(old+start,src+start,bytes);
            emit({op,bytes,start,i-start},src+start);
        }
    }
    bool snapshot(IDirect3DDevice9* d,const Packet& cmd) {
        DWORD fvf=0;
        Ref<IDirect3DVertexShader9> vs;
        if(FAILED(d->GetVertexShader(vs.out()))||FAILED(d->GetFVF(&fvf)))return false;
        if(!vs.p&&(fvf&D3DFVF_POSITION_MASK)==D3DFVF_XYZRHW){
            DWORD z=0;d->GetRenderState(D3DRS_ZENABLE,&z);
            if(!z&&world)hud=true;
            return false;
        }
        if(!world){
            D3DMATRIX projection{};DWORD z=0;
            world=SUCCEEDED(d->GetTransform(D3DTS_PROJECTION,&projection)) &&
                std::abs(projection._34-1)<.001f&&std::abs(projection._44)<.001f&&
                SUCCEEDED(d->GetRenderState(D3DRS_ZENABLE,&z))&&z;
        }
        // Some programmable models still use a fixed-function FVF.
        if(!fvf){
            Ref<IDirect3DVertexDeclaration9> decl;
            if(FAILED(d->GetVertexDeclaration(decl.out()))||!decl.p)return false;
            DWORD layout=program(decl.p,Layout);
            if(!layout)return false;
            state(Decl,0,0,layout);
            values.erase(DWORD(Fvf)<<24);
        }else{
            state(Fvf,0,0,fvf);values.erase(DWORD(Decl)<<24);
        }
        if(cmd.op==Draw || cmd.op==Indexed){
            Ref<IDirect3DVertexBuffer9> vertex;
            UINT offset=0,stride=0,frequency=0;
            if(FAILED(d->GetStreamSource(0,vertex.out(),&offset,&stride))||!vertex.p||
               FAILED(d->GetStreamSourceFreq(0,&frequency))||frequency!=1)return false;
            DWORD stream[]={mesh(vertex.p,false),offset,stride};
            if(!stream[0])return false;
            state(Stream,0,0,stream);
            if(cmd.op==Indexed){
                Ref<IDirect3DIndexBuffer9> ib;
                if(FAILED(d->GetIndices(ib.out()))||!ib.p)return false;
                DWORD id=mesh(ib.p,true);
                if(!id)return false;
                state(Index,0,0,id);
            }
        }
        Ref<IDirect3DPixelShader9> ps;
        if(FAILED(d->GetPixelShader(ps.out())))return false;
        state(VS,0,0,program(vs.p,Vertex));state(PS,0,0,program(ps.p,Pixel));
        Constants now;
        if(vs.p){
            if(FAILED(d->GetVertexShaderConstantF(0,now.vs[0],256)))return false;
            constants(VF,now.vs,previous.vs,!hadVS);
            if(SUCCEEDED(d->GetVertexShaderConstantI(0,now.vi[0],16)))constants(VI,now.vi,previous.vi,!hadVS);
            if(SUCCEEDED(d->GetVertexShaderConstantB(0,now.vb,16)))constants(VB,now.vb,previous.vb,!hadVS);
            hadVS=true;
        }
        if(ps.p){
            if(FAILED(d->GetPixelShaderConstantF(0,now.ps[0],224)))return false;
            constants(PF,now.ps,previous.ps,!hadPS);
            if(SUCCEEDED(d->GetPixelShaderConstantI(0,now.pi[0],16)))constants(PI,now.pi,previous.pi,!hadPS);
            if(SUCCEEDED(d->GetPixelShaderConstantB(0,now.pb,16)))constants(PB,now.pb,previous.pb,!hadPS);
            hadPS=true;
        }
        D3DVIEWPORT9 vp{};RECT rect{};D3DMATERIAL9 mat{};
        if(SUCCEEDED(d->GetViewport(&vp)))state(Viewport,0,0,vp);
        if(SUCCEEDED(d->GetScissorRect(&rect)))state(Scissor,0,0,rect);
        if(SUCCEEDED(d->GetMaterial(&mat)))state(Material,0,0,mat);
        DWORD x=0;
        static constexpr int rs[]={7,8,9,14,15,16,19,20,22,23,24,25,26,27,28,29,34,35,36,37,38,
            48,52,53,54,55,56,57,58,59,60,136,137,139,140,141,142,143,145,146,147,148,
            151,152,154,155,156,157,158,159,160,161,162,163,165,166,167,168,170,171,172,
            173,174,175,176,178,179,180,181,182,183,184,185,186,187,188,189,190,191,192,193,194,195,
            206,207,208,209};
        for(auto i:rs)if(SUCCEEDED(d->GetRenderState(D3DRENDERSTATETYPE(i),&x)))state(Render,i,0,x);
        for(int i=128;i<=135;i++)if(SUCCEEDED(d->GetRenderState(D3DRENDERSTATETYPE(i),&x)))state(Render,i,0,x);
        for(int i=0;i<6;i++){
            float p[4]{};
            if(SUCCEEDED(d->GetClipPlane(i,p)))state(Plane,i,0,p);
        }
        for(unsigned i=0;i<8;i++){
            BOOL enabled=FALSE;
            if(SUCCEEDED(d->GetLightEnable(i,&enabled))&&enabled){
                D3DLIGHT9 light{};
                if(SUCCEEDED(d->GetLight(i,&light)))state(Light,i,0,light);
            }
            state(Lit,i,0,enabled);
            for(int j:{1,2,3,4,5,6,7,8,9,10,11,22,23,24,26,27,28,32})
                if(SUCCEEDED(d->GetTextureStageState(i,D3DTEXTURESTAGESTATETYPE(j),&x)))state(Stage,i,j,x);
            for(int j=1;j<=13;j++)
                if(SUCCEEDED(d->GetSamplerState(i,D3DSAMPLERSTATETYPE(j),&x)))state(Sampler,i,j,x);
            Ref<IDirect3DBaseTexture9> tex;
            if(SUCCEEDED(d->GetTexture(i,tex.out())))state(Bind,i,0,texture(tex.p));
        }
        for(int i:{2,3,16,17,18,19,20,21,22,23,256,257,258,259}){
            D3DMATRIX m{};
            if(SUCCEEDED(d->GetTransform(D3DTRANSFORMSTATETYPE(i),&m)))state(Transform,i,0,m);
        }
        return true;
    }
    void submit(IDirect3DDevice9* d,Packet cmd,const void* ptr=nullptr) noexcept {
        if(failed||device!=d||hud||!mainTarget(d))return;
        try{
            group();
            if(!snapshot(d,cmd)){if(!hud)++info.skipped;return;}
            emit(cmd,ptr);++info.draws;inputs=world;
            if(cmd.op==Immediate||cmd.op==ImmediateIndexed){
                values.erase(DWORD(Stream)<<24);
                if(cmd.op==ImmediateIndexed)values.erase(DWORD(Index)<<24);
            }
        }catch(...){failed=true;}
    }
    void draw(IDirect3DDevice9* d,DWORD type,UINT first,UINT n) noexcept {submit(d,{Draw,0,type,first,n});}
    void draw(IDirect3DDevice9* d,DWORD type,INT base,UINT lo,UINT vertexCount,UINT start,UINT n) noexcept {
        submit(d,{Indexed,0,type,DWORD(base),lo,vertexCount,start,n});
    }
    void draw(IDirect3DDevice9* d,DWORD type,UINT n,const void* ptr,UINT stride) noexcept {
        uint64_t size=uint64_t(vertices(type,n))*stride;
        if(!ptr||!size||size>(8u<<20)){++info.skipped;return;}
        submit(d,{Immediate,DWORD(size),type,n,stride},ptr);
    }
    void draw(IDirect3DDevice9* d,DWORD type,UINT first,UINT vertexCount,UINT n,const void* indices,
              D3DFORMAT fmt,const void* points,UINT stride) noexcept {
        if(failed||device!=d||hud||!mainTarget(d))return;
        const DWORD step=fmt==D3DFMT_INDEX16?2:fmt==D3DFMT_INDEX32?4:0;
        const uint64_t ib=uint64_t(vertices(type,n))*step;
        const uint64_t vb=(uint64_t(first)+vertexCount)*stride;
        if(!indices||!points||!ib||!vb||ib>(8u<<20)||vb>(8u<<20)){++info.skipped;return;}
        Packet cmd{ImmediateIndexed,align4(DWORD(ib))+DWORD(vb),type,first,vertexCount,n,DWORD(fmt),stride};
        try{
            group();
            if(!snapshot(d,cmd)){if(!hud)++info.skipped;return;}
            std::vector<BYTE> data(cmd.size);
            memcpy(data.data(),indices,size_t(ib));
            memcpy(data.data()+align4(DWORD(ib))+size_t(first)*stride,
                static_cast<const BYTE*>(points)+size_t(first)*stride,size_t(vertexCount)*stride);
            emit(cmd,data.data());++info.draws;
            values.erase(DWORD(Stream)<<24);values.erase(DWORD(Index)<<24);
        }catch(...){failed=true;}
    }
};
inline Recorder recorder;
}

void lab::savePose(const tape::Joint *data,unsigned n,float t,DWORD checksum) noexcept {
    auto &r=tape::recorder;
    if(r.running&&!r.hud&&!r.failed&&r.frameBones<512){
        r.emit({tape::Bones,n*sizeof(*data),++r.frameBones,n,std::bit_cast<DWORD>(t),checksum},data);
        ++r.bones;
    }
}
namespace tape {

// Only the lab DLL exports this marker. Each opaque identity is a token,
// never a client pointer. RAII emits the cloud when a recorded model ends.
#pragma comment(linker,"/EXPORT:FENBLabModel=_FENBLabModel,@4")
extern "C" void __cdecl FENBLabModel(unsigned id,const float *origin) {
    static thread_local std::optional<native_refinement::Scope> model;
    model.reset();
    if(id)model.emplace(reinterpret_cast<void*>(uintptr_t(id)*16u),origin);
}
}
