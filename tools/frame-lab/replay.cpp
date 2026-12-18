// Hidden x86 D3D9 replay for locally produced FENB tapes.
#include "common.hpp"
#include "format.hpp"
#include "scene_tags.hpp"
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <set>
#pragma comment(lib,"d3d9.lib")
#pragma comment(lib,"user32.lib")
using namespace tape;
static void require(bool test,int line){
    if(!test)throw std::runtime_error("invalid frame or device at line "+std::to_string(line));
}
#define REQUIRE(x) require(bool(x),__LINE__)
static void ok(HRESULT result,int line){
    if(FAILED(result)){printf("HRESULT %08lx ",DWORD(result));require(false,line);}
}
#define DX(x) ok((x),__LINE__)
static long long tick(){LARGE_INTEGER t{};QueryPerformanceCounter(&t);return t.QuadPart;}
struct Object {
    Op op{};
    IUnknown* obj=nullptr;
    DWORD size=0,index=0;
    const Packet *descriptor=nullptr;
};
static std::vector<Object> objects;
template<class T> T* get(DWORD id,Op op){
    if(!id)return nullptr;
    REQUIRE(id<objects.size()&&objects[id].op==op&&objects[id].obj);
    return static_cast<T*>(objects[id].obj);
}
static IDirect3DDevice9* d;
static DWORD frameNo, drawCount;
using Commands=std::vector<const Packet*>;
static std::vector<Commands> frames;
static bool assumeSystemFans, halfSize;
static DWORD originalWidth, originalHeight;
using ModelMarker=void (__cdecl *)(unsigned,const float *);
static ModelMarker modelMarker=nullptr;
static void __cdecl ignoreModel(unsigned,const float*) {}
static bool noRaster=false;
static unsigned modelPackets=0, inputPackets=0;
static const BYTE* bytes(const Packet& p){return reinterpret_cast<const BYTE*>(&p+1);}
template<class T> const T* value(const Packet& p){
    REQUIRE(p.size>=sizeof(T));
    return reinterpret_cast<const T*>(bytes(p));
}
#include "poses.hpp"
static void update(const Packet& p){
    auto& o=objects.at(p.a);
    DWORD start=p.op==Mesh?0:p.b;
    REQUIRE(o.op==Mesh&&o.obj&&start<=o.size&&p.size<=o.size-start);
    auto write=[&](auto* b){
        void* ptr=nullptr;
        DX(b->Lock(start,p.size,&ptr,0));
        memcpy(ptr,bytes(p),p.size);DX(b->Unlock());
    };
    if(o.index)write(get<IDirect3DIndexBuffer9>(p.a,Mesh));
    else write(get<IDirect3DVertexBuffer9>(p.a,Mesh));
}
static void level(const Packet& p){
    auto t=get<IDirect3DTexture9>(p.a,Texture);
    D3DSURFACE_DESC desc{};
    REQUIRE(t);DX(t->GetLevelDesc(p.b,&desc));
    DWORD w,h;
    REQUIRE(pitch(desc.Format,desc.Width,desc.Height,w,h)&&w==p.c&&h==p.d&&uint64_t(w)*h==p.size);
    D3DLOCKED_RECT r{};DX(t->LockRect(p.b,&r,nullptr,0));
    REQUIRE(r.Pitch>=int(w));
    for(DWORD i=0;i<h;i++)memcpy(static_cast<BYTE*>(r.pBits)+size_t(i)*r.Pitch,bytes(p)+i*w,w);
    DX(t->UnlockRect(p.b));
}
static void create(const Packet& p){
    REQUIRE(p.a&&p.a<objects.size()&&!objects[p.a].obj);
    auto& o=objects[p.a];o.op=p.op;
    switch(p.op){
    case Mesh:{
        REQUIRE(p.size&&p.size<=16u<<20);
        o.size=p.size;o.index=p.c;
        if(p.c){
            IDirect3DIndexBuffer9* ib=nullptr;
            DX(d->CreateIndexBuffer(p.size,D3DUSAGE_WRITEONLY,D3DFORMAT(p.b),D3DPOOL_MANAGED,&ib,nullptr));o.obj=ib;
        }else{
            IDirect3DVertexBuffer9* vb=nullptr;
            const bool fan=p.size==80 && p.b==0x102;
            const bool system=fan && (p.d ? p.d==1+D3DPOOL_SYSTEMMEM && p.e==D3DUSAGE_WRITEONLY
                                           : assumeSystemFans);
            DX(d->CreateVertexBuffer(p.size,D3DUSAGE_WRITEONLY,p.b,
                                     system?D3DPOOL_SYSTEMMEM:D3DPOOL_MANAGED,&vb,nullptr));o.obj=vb;
        }
        update(p);break;
    }
    case Texture:{
        o.descriptor=&p;
        REQUIRE(p.b&&p.c&&p.b<=16384&&p.c<=16384&&p.e<=16&&p.size==24);
        IDirect3DTexture9* t=nullptr;
        DX(d->CreateTexture(p.b,p.c,p.e,0,D3DFORMAT(p.d),D3DPOOL_MANAGED,&t,nullptr));o.obj=t;
        const GUID* tags[]={&GrassTag,&EmitterTag,&MaterialTag,&SfxTag,&TreeTag,&GlowTag};
        auto q=value<DWORD>(p);
        for(int i=0;i<6;i++)if(q[i])DX(t->SetPrivateData(*tags[i],q+i,4,0));
        break;
    }
    case Layout:{
        REQUIRE(p.size>=8&&p.size<=65*8&&p.size%8==0&&value<D3DVERTEXELEMENT9>(p)[p.size/8-1].Stream==0xff);
        IDirect3DVertexDeclaration9* v=nullptr;
        DX(d->CreateVertexDeclaration(value<D3DVERTEXELEMENT9>(p),&v));o.obj=v;break;
    }
    case Vertex:case Pixel:{
        auto q=value<DWORD>(p);
        REQUIRE(p.size>=8&&p.size<=65536&&p.size%4==0&&q[p.size/4-1]==0xffff);
        if(p.op==Vertex){
            IDirect3DVertexShader9* v=nullptr;DX(d->CreateVertexShader(q,&v));o.obj=v;
        }else{
            IDirect3DPixelShader9* v=nullptr;DX(d->CreatePixelShader(q,&v));o.obj=v;
        }
        break;
    }
    default:REQUIRE(false);
    }
}
static void parse(const BYTE* tape,const Header& h){
    size_t pos=sizeof(h);
    bool active=false;
    objects.resize(h.assets+1);
    std::vector<bool> dynamic(h.assets+1);
    while(pos<h.bytes){
        REQUIRE(h.bytes-pos>=sizeof(Packet));
        auto& p=*reinterpret_cast<const Packet*>(tape+pos);pos+=sizeof(Packet);
        REQUIRE(p.size<=limit&&align4(p.size)<=h.bytes-pos);
        pos+=align4(p.size);
        switch(p.op){
        case Frame:REQUIRE(!active);frames.emplace_back();active=true;continue;
        case End:REQUIRE(active);active=false;continue;
        default:REQUIRE(active);
        }
        switch(p.op){
        case Mesh:case Texture:case Vertex:case Pixel:case Layout:create(p);break;
        case Level:level(p);if(p.b==0&&objects.at(p.a).size++)dynamic.at(p.a)=true;break;
        case Patch:dynamic.at(p.a)=true;break;
        default:break;
        }
        if(p.op==Model){
            REQUIRE(h.format==2 && modelMarker && (!p.size || (p.a && p.size==12)) && p.a<=1000000);
            if(p.a)++modelPackets;
        }
        if(p.op>=Render&&p.op<=Bind&&p.f==1)++inputPackets;
        frames.back().push_back(&p);
    }
    REQUIRE(!active&&frames.size()==h.frames&&!frames.empty());
    // Static assets upload once. Restore mutable meshes and changing texture
    // levels at the start of each route so the first view stays repeatable.
    for(auto& list:frames){
        std::erase_if(list,[&](const Packet* p){
            if(p->op==Mesh||p->op==Level)return !dynamic.at(p->a);
            return p->op==Vertex||p->op==Pixel||p->op==Layout||p->op==Texture;
        });
    }
}
// Only prepare complete single-level snapshots that are not bound at
// update time. The recorded render target's production is outside the tape.
// Swapping the backing resource preserves per-view pixels without a CPU
// upload or a write-after-read stall on every loop through the route.
static std::unordered_map<const Packet*,IUnknown*> resident;
static std::unordered_map<DWORD,IUnknown*> original;
static void prepareSnapshots(){
    std::unordered_map<DWORD,DWORD> slots;
    std::vector<bool> unsafe(objects.size());
    size_t bytes=0;
    for(int pass=0;pass<2;++pass)for(auto &frame:frames)for(auto p:frame){
        if(p->op==Bind)slots[p->a]=*value<DWORD>(*p);
        if(p->op!=Level || !pass)continue;
        REQUIRE(p->a<objects.size() && objects[p->a].descriptor);
        for(auto [slot,id]:slots)if(id==p->a)unsafe[id]=true;
        if(p->b || objects[p->a].descriptor->e!=1)unsafe[p->a]=true;
    }
    for(auto &frame:frames)for(auto p:frame)if(p->op==Level && !unsafe[p->a]){
        auto &o=objects[p->a];
        bytes+=p->size;
        REQUIRE(bytes<=(96u<<20) && resident.size()<256);
        original.emplace(p->a,o.obj);
        o.obj=nullptr;
        create(*o.descriptor);
        level(*p);
        resident.emplace(p,o.obj);
    }
    REQUIRE(!resident.empty());
    printf("resident_versions=%u resident_bytes=%u\n",unsigned(resident.size()),unsigned(bytes));
}
static void execute(const Packet& p){
    auto data=bytes(p);
    auto x=p.size>=4?*value<DWORD>(p):0;
    if(p.op>=VF&&p.op<=PB){
        REQUIRE(p.b&&p.b<=256&&p.size==p.b*((p.op==VB||p.op==PB)?4:16));
    }
    // A diagnostic control for the cost of state and upload traffic alone.
    // Preserve documented binding side effects of the two UP calls.
    if(noRaster && p.op>=Draw && p.op<=ImmediateIndexed){
        if(p.op==Immediate || p.op==ImmediateIndexed)DX(d->SetStreamSource(0,nullptr,0,0));
        if(p.op==ImmediateIndexed)DX(d->SetIndices(nullptr));
        return;
    }
    switch(p.op){
    case Bones:pose_lab::use(p);break;
    case Model:modelMarker(p.a,p.size?value<float>(p):nullptr);break;
    case Mesh:case Patch:update(p);break;
    case Level:{
        const auto it=resident.find(&p);
        if(it!=resident.end())objects[p.a].obj=it->second;
        else level(p);
        break;
    }
    case Clear:DX(d->Clear(0,nullptr,p.a,p.b,std::bit_cast<float>(p.c),p.d));break;
    case Render:DX(d->SetRenderState(D3DRENDERSTATETYPE(p.a),x));break;
    case Stage:DX(d->SetTextureStageState(p.a,D3DTEXTURESTAGESTATETYPE(p.b),x));break;
    case Sampler:DX(d->SetSamplerState(p.a,D3DSAMPLERSTATETYPE(p.b),x));break;
    case Transform:DX(d->SetTransform(D3DTRANSFORMSTATETYPE(p.a),value<D3DMATRIX>(p)));break;
    case Material:DX(d->SetMaterial(value<D3DMATERIAL9>(p)));break;
    case Light:DX(d->SetLight(p.a,value<D3DLIGHT9>(p)));break;
    case Lit:DX(d->LightEnable(p.a,x));break;
    case Viewport:{
        auto v=*value<D3DVIEWPORT9>(p);
        if(halfSize){
            REQUIRE(!v.X && !v.Y && v.Width==originalWidth && v.Height==originalHeight);
            v.Width=(v.Width+1)/2;
            v.Height=(v.Height+1)/2;
        }
        DX(d->SetViewport(&v));break;
    }
    case Scissor:{
        auto s=*value<RECT>(p);
        if(halfSize){
            REQUIRE(!s.left && !s.top && s.right==LONG(originalWidth) && s.bottom==LONG(originalHeight));
            s.right=(s.right+1)/2;
            s.bottom=(s.bottom+1)/2;
        }
        DX(d->SetScissorRect(&s));break;
    }
    case Plane:REQUIRE(p.size==16);DX(d->SetClipPlane(p.a,value<float>(p)));break;
    case VS:DX(d->SetVertexShader(get<IDirect3DVertexShader9>(x,Vertex)));break;
    case PS:DX(d->SetPixelShader(get<IDirect3DPixelShader9>(x,Pixel)));break;
    case VF:DX(d->SetVertexShaderConstantF(p.a,value<float>(p),p.b));break;
    case VI:DX(d->SetVertexShaderConstantI(p.a,value<int>(p),p.b));break;
    case VB:DX(d->SetVertexShaderConstantB(p.a,value<BOOL>(p),p.b));break;
    case PF:DX(d->SetPixelShaderConstantF(p.a,value<float>(p),p.b));break;
    case PI:DX(d->SetPixelShaderConstantI(p.a,value<int>(p),p.b));break;
    case PB:DX(d->SetPixelShaderConstantB(p.a,value<BOOL>(p),p.b));break;
    case Fvf:DX(d->SetFVF(x));break;
    case Decl:DX(d->SetVertexDeclaration(get<IDirect3DVertexDeclaration9>(x,Layout)));break;
    case Stream:REQUIRE(p.size==12&&!objects.at(x).index);DX(d->SetStreamSource(0,get<IDirect3DVertexBuffer9>(x,Mesh),value<DWORD>(p)[1],value<DWORD>(p)[2]));break;
    case Index:REQUIRE(!x||objects.at(x).index);DX(d->SetIndices(get<IDirect3DIndexBuffer9>(x,Mesh)));break;
    case Bind:DX(d->SetTexture(p.a,get<IDirect3DTexture9>(x,Texture)));break;
    case Draw:DX(d->DrawPrimitive(D3DPRIMITIVETYPE(p.a),p.b,p.c));++drawCount;break;
    case Indexed:DX(d->DrawIndexedPrimitive(D3DPRIMITIVETYPE(p.a),INT(p.b),p.c,p.d,p.e,p.f));++drawCount;break;
    case ImmediateIndexed:{
        REQUIRE(p.d<(1u<<24)&&(p.e==D3DFMT_INDEX16||p.e==D3DFMT_INDEX32));
        unsigned ib=align4(vertices(p.a,p.d)*(p.e==D3DFMT_INDEX16?2:4));
        REQUIRE(ib&&p.f&&p.b<=(1u<<24)&&p.c<=(1u<<24)&&(uint64_t(p.b)+p.c)*p.f+ib==p.size);
        DX(d->DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE(p.a),p.b,p.c,p.d,data,D3DFORMAT(p.e),data+ib,p.f));
        ++drawCount;break;
    }
    case Immediate:
        REQUIRE(p.b<(1u<<24)&&uint64_t(vertices(p.a,p.b))*p.c==p.size&&p.size);
        DX(d->DrawPrimitiveUP(D3DPRIMITIVETYPE(p.a),p.b,data,p.c));++drawCount;break;
    default:REQUIRE(false);
    }
}

// A normal tape stores changes. Re-submit known bindings and paired resets to stress
// the application-facing setter path, without guessing unknown values.
// This workload is synthetic, not a reconstruction of the native call order.
static Commands repeatedInputs(const Commands &commands) {
    Commands result;
    const Packet *render[256]{}, *stage[2][8]{}, *texture[2]{}, *layout=nullptr,
                 *vs=nullptr, *stream=nullptr;
    struct Reset { Packet op; DWORD value; };
    static_assert(sizeof(Reset)==sizeof(Packet)+4);
    static const Reset depth{{Render,4,D3DRS_ZWRITEENABLE},TRUE},
                       lighting{{Render,4,D3DRS_LIGHTING},TRUE}, clearDecl{{Decl,4},0};
    unsigned serial=0;
    for (auto *p:commands) {
        switch (p->op) {
        case Render: if(p->a<256)render[p->a]=p;break;
        case Stage: if(p->a<2 && p->b<8)stage[p->a][p->b]=p;break;
        case Bind: if(p->a<2)texture[p->a]=p;break;
        case Fvf: layout=p;break;
        case Decl: layout=nullptr;break;
        case VS: vs=p;break;
        case Stream: stream=p;break;
        case Immediate: case ImmediateIndexed: stream=nullptr;break;
        case Draw: case Indexed: {
            if (!layout) break;
            bool fan=*value<DWORD>(*layout)==0x102 && p->op==Draw && p->a==D3DPT_TRIANGLEFAN;
            // In a burst, some particles rebind only the animated texture.
            if (fan && (++serial%3)) {
                if (texture[0]) result.push_back(texture[0]);
                break;
            }
            auto repeat=[&](const Packet *v){if(v)result.push_back(v);};
            if (fan && render[D3DRS_ZWRITEENABLE]) repeat(&depth.op);
            if (fan && render[D3DRS_LIGHTING]) repeat(&lighting.op);
            for (auto k:{D3DRS_ZWRITEENABLE,D3DRS_LIGHTING,D3DRS_CULLMODE,D3DRS_ALPHABLENDENABLE,
                         D3DRS_ALPHATESTENABLE,D3DRS_SRCBLEND,D3DRS_DESTBLEND}) repeat(render[k]);
            for (int k=1;k<=6;++k)repeat(stage[0][k]);
            repeat(stage[1][1]);repeat(stage[1][4]);
            repeat(vs);
            if (fan) repeat(&clearDecl.op);
            repeat(layout);repeat(stream);
            repeat(texture[0]);repeat(texture[1]);
            break;
        }
        default: break;
        }
        result.push_back(p);
    }
    return result;
}

// An online replay control. Resources are owned by the tape, and there are
// no getters on this stream. No prepass, allocations or saved decisions from
// another frame. Preserve the order of the last writes for each draw.
struct OnlineInputs {
    static constexpr unsigned unknown=1408, stream=1392, index=1393;
    struct Slot { const Packet *last=nullptr; unsigned position=0; };
    Slot slots[unknown]{};
    struct Pending { const Packet *cmd; Slot *slot; };
    Pending queue[256];
    unsigned count=0;
    static unsigned key(const Packet &p) {
        switch(p.op){
        case Render: return p.a<256 ? p.a : unknown;
        case Stage: return p.a<8 && p.b<64 ? 256+p.a*64+p.b : unknown;
        case Sampler: return p.a<16 && p.b<16 ? 768+p.a*16+p.b : unknown;
        case Transform:return p.a<320 ? 1024+p.a : unknown;
        case Bind: return p.a<16 ? 1344+p.a : unknown;
        case Material:return 1360;
        case VS:return 1361;
        case PS:return 1362;
        case Fvf:case Decl:return 1363;
        case Stream:return stream;
        case Index:return index;
        default:return unknown;
        }
    }
    void flush(){
        for(unsigned i=0;i<count;++i){
            auto [p,slot]=queue[i];
            if(!p)continue;
            slot->position=0;
            auto last=slot->last;
            if(last && last->op==p->op && last->size==p->size &&
               (p->size==4? *value<DWORD>(*last)==*value<DWORD>(*p):
                            !memcmp(bytes(*last),bytes(*p),p->size)))continue;
            execute(*p);
            slot->last=p;
        }
        count=0;
    }
    void run(const Commands& commands){
        for(auto p:commands){
            unsigned k=key(*p);
            if(k!=unknown){
                if(count==std::size(queue))flush();
                auto &slot=slots[k];
                if(slot.position)queue[slot.position-1].cmd=nullptr;
                queue[count++]={p,&slot};
                slot.position=count;
                continue;
            }
            if(count)flush();
            execute(*p);
            if(p->op==Immediate || p->op==ImmediateIndexed){
                slots[stream].last=nullptr;
                if(p->op==ImmediateIndexed)slots[index].last=nullptr;
            }
            if(p->op==Level)
                for(unsigned i=1344;i<1360;++i)slots[i].last=nullptr;
        }
        flush();
    }
};

// An optimistic lower bound on D3D9 input traffic. Do all analysis outside
// the timed loop. Preserve the order of surviving writes and every draw.
// The mod can observe intermediate changes, so verify images independently.
static void compactInputs() {
    unsigned replaced=0, repeated=0;
    for(auto &frame:frames) {
        Commands out;
        out.reserve(frame.size());
        std::unordered_map<uint64_t,const Packet*> applied;
        std::unordered_map<uint64_t,size_t> pending;
        const auto key=[](const Packet &p) {
            // FVF and vertex declarations change the same layout.
            const auto op=p.op==Decl ? Fvf : p.op;
            REQUIRE(p.a<=0xffffff && p.b<=0xffffff);
            return (uint64_t(op)<<48) | (uint64_t(p.a)<<24) | p.b;
        };
        size_t begin=0;
        auto commit=[&] {
            for(size_t i=begin;i<out.size();++i) {
                auto p=out[i];
                if(!p)continue;
                auto &prev=applied[key(*p)];
                if(prev && prev->op==p->op && prev->size==p->size &&
                   !memcmp(bytes(*prev),bytes(*p),p->size)) {
                    out[i]=nullptr;
                    ++repeated;
                } else prev=p;
            }
            pending.clear();
        };
        for(auto p:frame) {
            const bool scalar=p->op==Render || p->op==Stage || p->op==Sampler ||
                p->op==Transform || p->op==Material || p->op==VS || p->op==PS ||
                (p->op>=Fvf && p->op<=Bind);
            if(scalar) {
                auto [it,first]=pending.emplace(key(*p),out.size());
                if(!first) {
                    out[it->second]=nullptr;
                    it->second=out.size();
                    ++replaced;
                }
                out.push_back(p);
                continue;
            }
            commit();
            if(p->op==Immediate || p->op==ImmediateIndexed) {
                applied.erase(key(Packet{Stream}));
                if(p->op==ImmediateIndexed)applied.erase(key(Packet{Index}));
            }
            out.push_back(p);
            begin=out.size();
        }
        commit();
        std::erase(out,nullptr);
        frame.swap(out);
    }
    printf("replaced=%u repeated=%u\n",replaced,repeated);
}

// Diagnostic exclusions happen on the immutable command list before timing.
// Keep the full state traffic, assets, pose jobs, UP draws and model markers.
// UP draws must preserve their stream/index clearing side effects.
static void excludeDraws() {
    char option[24]{};
    auto size=GetEnvironmentVariableA("FENB_REPLAY_EXCLUDE",option,sizeof(option));
    if(!size)return;
    REQUIRE(size<sizeof(option));
    const std::string group(option);
    const bool groups=group=="groups" || group=="groupsfx";
    REQUIRE(groups || group=="replicas" || group=="fans" || group=="rigid" || group=="shader" ||
            group=="terrain" || group=="mesh");
    DWORD onlyTexture=0;
    char textureId[16]{};
    if(auto n=GetEnvironmentVariableA("FENB_REPLAY_FAN_TEXTURE",textureId,sizeof(textureId))){
        REQUIRE(n<sizeof(textureId) && group=="fans");
        char* end=nullptr;
        onlyTexture=strtoul(textureId,&end,10);
        REQUIRE(!*end && onlyTexture && onlyTexture<objects.size() && objects[onlyTexture].op==Texture);
        printf("fan_texture=%lu\n",onlyTexture);
    }
    unsigned removed=0;
    for(auto &frame:frames) {
        DWORD fvf=0,texture=0,decl=0,vs=0,ps=0,index=0;
        std::array<DWORD,3> stream{};
        const Packet *previous=nullptr;
        using MaterialKey=std::array<DWORD,7>;
        MaterialKey lastKey{};
        std::array<DWORD,3> lastStream{};
        DWORD lastIndex=0;
        std::set<MaterialKey> seen;
        bool shader=false;
        std::erase_if(frame,[&](const Packet *p){
            if(p->op==Fvf){fvf=*value<DWORD>(*p);decl=0;}
            if(p->op==Decl){fvf=0;decl=*value<DWORD>(*p);}
            if(p->op==Bind && p->a==0)texture=*value<DWORD>(*p);
            if(p->op==VS){vs=*value<DWORD>(*p);shader=vs!=0;}
            if(p->op==PS)ps=*value<DWORD>(*p);
            if(p->op==Stream){REQUIRE(p->size==sizeof(stream));memcpy(stream.data(),bytes(*p),sizeof(stream));}
            if(p->op==Index)index=*value<DWORD>(*p);
            if(p->op==Clear || p->op==Immediate || p->op==ImmediateIndexed ||
               (p->op==Patch && (p->a==lastIndex || p->a==lastStream[0])) ||
               (p->op==Level && p->a==lastKey[6]))previous=nullptr;
            const bool indexed=p->op==Indexed;
            const bool fan=p->op==Draw && !shader && fvf==0x102 && p->a==D3DPT_TRIANGLEFAN && p->c==2;
            // Optimistic cost experiments only. Omitted draws contribute
            // neither geometry nor pixels. Never use these keys for merging.
            if(indexed || p->op==Draw){
                const MaterialKey key={DWORD(p->op),p->a,fvf,decl,vs,ps,texture};
                const bool replica=group=="replicas" && indexed && previous && key==lastKey &&
                    stream==lastStream && index==lastIndex && !memcmp(previous,p,sizeof(Packet));
                previous=indexed?p:nullptr;
                lastStream=stream;lastIndex=index;lastKey=key;
                if(replica || (groups && (indexed || (group=="groupsfx" && fan)) && !seen.insert(key).second)){
                    ++removed;
                    return true;
                }
            }
            const bool skip=(group=="fans" && fan && (!onlyTexture || onlyTexture==texture)) || (indexed && (
                (group=="shader" && shader) || (group=="terrain" && !shader && fvf==0x212) ||
                (group=="rigid" && !shader && fvf==0x112) || group=="mesh"));
            if(skip)++removed;
            return skip;
        });
    }
    REQUIRE(removed>0);
    printf("excluded=%u\\n",removed);
}

static void finishWorld(){
    // Force FENB's normal pre-HUD boundary without drawing any HUD pixels.
    DX(d->SetVertexShader(nullptr));DX(d->SetPixelShader(nullptr));
    DX(d->SetRenderState(D3DRS_ZENABLE,FALSE));DX(d->SetRenderState(D3DRS_COLORWRITEENABLE,15));
    DX(d->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE));
    struct Point{float x,y,z,w;DWORD color;};
    Point tri[3]={{-10,-10,0,1,0},{-9,-10,0,1,0},{-10,-9,0,1,0}};
    DX(d->DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,tri,sizeof(Point)));
}
static void snapshot(const Header& h,UINT i){
    IDirect3DSurface9* rt=nullptr,*sys=nullptr;
    DX(d->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&rt));
    D3DSURFACE_DESC desc{};DX(rt->GetDesc(&desc));
    REQUIRE(desc.Format==D3DFMT_X8R8G8B8||desc.Format==D3DFMT_A8R8G8B8);
    DX(d->CreateOffscreenPlainSurface(h.width,h.height,desc.Format,D3DPOOL_SYSTEMMEM,&sys,nullptr));
    DX(d->GetRenderTargetData(rt,sys));D3DLOCKED_RECT r{};DX(sys->LockRect(&r,nullptr,D3DLOCK_READONLY));
    FILE* out=nullptr;
    REQUIRE(!fopen_s(&out,("view-"+std::to_string(i)+".raw").c_str(),"wb"));
    for(DWORD y=0;y<h.height;y++)REQUIRE(fwrite(static_cast<BYTE*>(r.pBits)+size_t(y)*r.Pitch,4,h.width,out)==h.width);
    fclose(out);DX(sys->UnlockRect());rt->Release();sys->Release();
}
IDirect3D9 *create9On12(HMODULE system) {
    // D3D9On12 uses the default D3D12 device and queue when both are omitted.
    struct Options {
        BOOL enabled;
        IUnknown *device, *queues[2];
        UINT count, nodeMask;
    } options{TRUE, nullptr, {}, 0, 0};
    using Create = IDirect3D9 *(WINAPI *)(UINT, Options *, UINT);
    const auto create = reinterpret_cast<Create>(GetProcAddress(system, "Direct3DCreate9On12"));
    return create ? create(D3D_SDK_VERSION, &options, 1) : nullptr;
}
static int run(int argc,wchar_t** argv){
    REQUIRE(argc==3||argc==5);
    const int samples=std::clamp(_wtoi(argv[2]),1,400);
    HANDLE file=CreateFileW(argv[1],GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    LARGE_INTEGER size{};
    REQUIRE(file!=INVALID_HANDLE_VALUE&&GetFileSizeEx(file,&size)&&size.QuadPart>=int(sizeof(Header))&&size.QuadPart<=limit);
    HANDLE mapping=CreateFileMappingW(file,nullptr,PAGE_READONLY,0,0,nullptr);REQUIRE(mapping);
    auto ptr=static_cast<const BYTE*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,0));REQUIRE(ptr);
    auto h=*reinterpret_cast<const Header*>(ptr);
    REQUIRE(h.signature==magic&&(h.format==version||h.format==2)&&h.bytes==size.QuadPart&&h.assets<100000&&h.frames<=10);
    REQUIRE(h.width&&h.width<=8192&&h.height&&h.height<=8192);
    printf("tape %lux%lu frames=%lu draws=%lu assets=%lu missing=%lu skipped=%lu\n",h.width,h.height,h.frames,h.draws,h.assets,h.missing,h.skipped);
    halfSize=GetEnvironmentVariableW(L"FENB_REPLAY_HALF",nullptr,0)!=0;
    if(halfSize){
        REQUIRE(GetEnvironmentVariableW(L"FENB_REPLAY_THROUGHPUT",nullptr,0));
        originalWidth=h.width; originalHeight=h.height;
        h.width=(h.width+1)/2; h.height=(h.height+1)/2;
        puts("half_size=1");
    }
    WNDCLASSW c{};c.lpfnWndProc=DefWindowProcW;c.lpszClassName=L"D3D Window";c.hInstance=GetModuleHandleW(nullptr);
    REQUIRE(RegisterClassW(&c));
    HWND w=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,c.lpszClassName,L"",WS_POPUP,0,0,256,256,nullptr,nullptr,c.hInstance,nullptr);
    REQUIRE(w&&!IsWindowVisible(w)&&GetForegroundWindow()!=w);
    const bool on12=GetEnvironmentVariableW(L"FENB_REPLAY_ON12",nullptr,0)!=0;
    auto api=on12?create9On12(GetModuleHandleW(L"d3d9.dll")):Direct3DCreate9(D3D_SDK_VERSION);
    REQUIRE(api);
    // Verify the actual backend before wrapping the device.
    if(on12){
        IDirect3DDevice9 *probe=nullptr;
        D3DPRESENT_PARAMETERS test{};
        test.Windowed=TRUE;test.SwapEffect=D3DSWAPEFFECT_DISCARD;test.hDeviceWindow=w;
        test.BackBufferWidth=16;test.BackBufferHeight=16;
        DX(api->CreateDevice(0,D3DDEVTYPE_HAL,w,D3DCREATE_HARDWARE_VERTEXPROCESSING,&test,&probe));
        constexpr GUID bridge={0xe7fda234,0xb589,0x4049,{0x94,0x0d,0x88,0x78,0x97,0x75,0x31,0xc8}};
        IUnknown *check=nullptr;
        DX(probe->QueryInterface(bridge,reinterpret_cast<void**>(&check)));
        check->Release();probe->Release();
        puts("on12=1");
    }
    if(GetEnvironmentVariableW(L"FENB_REPLAY_DRIVER",nullptr,0)){
        modelMarker=ignoreModel;
        puts("driver_only=1");
    }else{
        auto lib=LoadLibraryW(L".\\mods\\FENB.dll");REQUIRE(lib);
        auto adopt=reinterpret_cast<void(WINAPI*)(IDirect3D9**)>(GetProcAddress(lib,"FlyffMod_WrapDirect3D9"));REQUIRE(adopt);adopt(&api);
        modelMarker=reinterpret_cast<ModelMarker>(GetProcAddress(lib,"FENBLabModel"));
    }
    D3DPRESENT_PARAMETERS pp{};pp.Windowed=TRUE;pp.SwapEffect=D3DSWAPEFFECT_DISCARD;pp.hDeviceWindow=w;
    pp.BackBufferWidth=h.width;pp.BackBufferHeight=h.height;pp.EnableAutoDepthStencil=TRUE;
    pp.AutoDepthStencilFormat=D3DFMT_D24S8;pp.PresentationInterval=D3DPRESENT_INTERVAL_IMMEDIATE;
    DX(api->CreateDevice(0,D3DDEVTYPE_HAL,w,D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,&d));
    assumeSystemFans=GetEnvironmentVariableW(L"FENB_REPLAY_SYSTEM_FANS",nullptr,0)!=0;
    noRaster=GetEnvironmentVariableW(L"FENB_REPLAY_NO_RASTER",nullptr,0)!=0;
    if(noRaster){
        REQUIRE(GetEnvironmentVariableW(L"FENB_REPLAY_THROUGHPUT",nullptr,0));
        puts("no_raster=1");
    }
    parse(ptr,h);
    printf("measured_inputs=%u model_scopes=%u\n",inputPackets,modelPackets);
    char selected[12]{};
    if(const DWORD n=GetEnvironmentVariableA("FENB_REPLAY_STATIC_VIEW",selected,sizeof(selected))){
        REQUIRE(n<sizeof(selected));
        char *end=nullptr;
        auto view=strtoul(selected,&end,10);
        REQUIRE(end!=selected && !*end && view<h.frames);
        // Recreate the selected view's resources once, including all earlier
        // patches. Reject views that rewrite anything already bound. A route
        // still has the same length so the queue drains at the same cadence.
        Commands commands;
        std::vector<bool> bound(objects.size());
        for(unsigned j=0;j<=view;++j)for(auto p:frames[j]){
            if(p->op==Level || p->op==Patch || p->op==Mesh){
                REQUIRE(!bound.at(p->a));
                execute(*p);
            }else if(j==view){
                if(p->op==Stream || p->op==Index || p->op==Bind)
                    bound.at(*value<DWORD>(*p))=true;
                commands.push_back(p);
            }
        }
        for(auto& frame:frames)frame=commands;
    }
    if(GetEnvironmentVariableW(L"FENB_REPLAY_RESIDENT",nullptr,0)){
        REQUIRE(!GetEnvironmentVariableW(L"FENB_REPLAY_STATIC_VIEW",nullptr,0));
        prepareSnapshots();
    }
    IDirect3DQuery9* fence=nullptr;DX(d->CreateQuery(D3DQUERYTYPE_EVENT,&fence));
    LARGE_INTEGER freq;QueryPerformanceFrequency(&freq);double ms=1000./double(freq.QuadPart);
    FILE* csv=nullptr;REQUIRE(!fopen_s(&csv,"frames.csv","w"));
    const bool throughput=GetEnvironmentVariableW(L"FENB_REPLAY_THROUGHPUT",nullptr,0)!=0;
    fprintf(csv,"%s",throughput ? "iteration,views,route_ms,cycles\n" :
                                   "iteration,view,draws,submit_ms,complete_ms\n");
    // Give each DLL a full route at a time. Never include a wait in the
    // measured interval or overlap GPU work from the two replay devices.
    HANDLE turns[2]{};
    int side=0;
    if(argc==5){
        side=_wtoi(argv[4]);
        REQUIRE(side==0||side==1);
        for(int i=0;i<2;++i){
            auto name=std::wstring(argv[3])+std::to_wstring(i);
            turns[i]=CreateEventW(nullptr,FALSE,i==0,name.c_str());
            REQUIRE(turns[i]);
        }
    }
    char cpuIndex[12]{};
    if(const DWORD size=GetEnvironmentVariableA("FENB_REPLAY_CPU",cpuIndex,sizeof(cpuIndex))){
        REQUIRE(size<sizeof(cpuIndex));
        char *end=nullptr;
        const auto index=strtoul(cpuIndex,&end,10);
        REQUIRE(end!=cpuIndex && !*end && index<sizeof(DWORD_PTR)*8);
        REQUIRE(SetThreadAffinityMask(GetCurrentThread(),DWORD_PTR(1)<<index));
    }
    if (GetEnvironmentVariableW(L"FENB_REPLAY_REPEAT_INPUTS",nullptr,0))
        for (auto &frame:frames) frame=repeatedInputs(frame);
    const bool online=GetEnvironmentVariableW(L"FENB_REPLAY_ONLINE",nullptr,0)!=0;
    if(online)puts("online=1");
    excludeDraws();
    if(GetEnvironmentVariableW(L"FENB_REPLAY_COMPACT",nullptr,0))compactInputs();
    pose_lab::init();
    long long routeStart=0;
    ULONG64 cycleStart=0;
    for(int k=-10;k<samples;k++)for(UINT i=0;i<h.frames;i++){
        if(!i&&turns[side])REQUIRE(WaitForSingleObject(turns[side],30000)==WAIT_OBJECT_0);
        MSG msg;while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE))DispatchMessageW(&msg);
        REQUIRE(!IsWindowVisible(w)&&GetForegroundWindow()!=w);
        drawCount=0;
        auto start=tick();
        if(!i){
            routeStart=start;
            REQUIRE(QueryThreadCycleTime(GetCurrentThread(),&cycleStart));
        }
        pose_lab::dispatch(i);
        DX(d->BeginScene());
        if(online)OnlineInputs{}.run(frames[i]);
        else for(auto p:frames[i])execute(*p);
        if(modelPackets)modelMarker(0,nullptr);
        finishWorld();
        DX(d->EndScene());auto cpu=tick();
        // Measure pipelined throughput separately from isolated frame latency.
        // Drain the GPU only at the end of the route, before handing it off.
        if(throughput){
            DX(d->Present(nullptr,nullptr,nullptr,nullptr));
            if(i+1<h.frames)continue;
        }
        DX(fence->Issue(D3DISSUE_END));
        HRESULT result;
        while((result=fence->GetData(nullptr,0,D3DGETDATA_FLUSH))==S_FALSE){REQUIRE((tick()-cpu)*ms<5000);Sleep(0);}
        DX(result);
        if(throughput){
            if(k>=0){
                ULONG64 cycles=0;
                REQUIRE(QueryThreadCycleTime(GetCurrentThread(),&cycles));
                fprintf(csv,"%d,%lu,%.6f,%llu\n",k,h.frames,(tick()-routeStart)*ms,cycles-cycleStart);
            }
        } else {
            if(k>=0)fprintf(csv,"%d,%u,%lu,%.6f,%.6f\n",k,i,drawCount,(cpu-start)*ms,(tick()-start)*ms);
            if(k==samples-1)snapshot(h,i);
            DX(d->Present(nullptr,nullptr,nullptr,nullptr));
        }
        if(i+1==h.frames&&turns[1-side])REQUIRE(SetEvent(turns[1-side]));
    }
    for(auto handle:turns)if(handle)CloseHandle(handle);
    pose_lab::finish();
    fclose(csv);fence->Release();
    for(auto [id,obj]:original)objects[id].obj=obj;
    for(auto [packet,obj]:resident)obj->Release();
    for(auto& o:objects)if(o.obj)o.obj->Release();
    d->Release();api->Release();DestroyWindow(w);
    UnmapViewOfFile(ptr);CloseHandle(mapping);CloseHandle(file);
    puts("headless=1");return 0;
}
int wmain(int argc,wchar_t** argv){
    SetErrorMode(SEM_NOGPFAULTERRORBOX|SEM_FAILCRITICALERRORS);
    try{return run(argc,argv);}catch(const std::exception& e){puts(e.what());return 2;}
}
