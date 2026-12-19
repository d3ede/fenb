#include "optimization.hpp"
#include "desert_wind.hpp"
#include "performance/phase_metrics.hpp"
#include "native_binding.hpp"
#include "actor_visibility.hpp"
#include "render_pose.hpp"
#include "performance/performance.hpp"

bool performance::nativePoses() { return render_pose::control.installed; }
#ifdef FENB_FRAME_PROFILE
#include "frame_profile.hpp"
#endif
#include <map>
#include <sstream>

namespace optimization_detail {
template<class T> T &field(void *p,size_t offset) { return *reinterpret_cast<T *>(static_cast<unsigned char *>(p)+offset); }
using Render=void(__thiscall *)(void *,void *);
using Resolve=BOOL(__thiscall *)(void *,uint32_t,void **);
struct Binding {
    unsigned char *call=nullptr;
    Render render=nullptr;
    void ***data=nullptr;
    int *size=nullptr;
    void **player=nullptr;
    explicit operator bool() const { return call&&render&&data&&size&&player; }
};
Binding discover() {
    const auto module=native_patch::image();
    // FPS adapters may already have installed their verified substitutions.
    // Reuse their validated binding instead of rescanning patched instructions.
    if((native_binding::cached.module!=module||!native_binding::cached.valid)&&!native_binding::prepare(module))return {};
    auto **player=reinterpret_cast<void **>(native_binding::cached.address(0x842168));
    if(!player)return {};
    client_detail::Image image(module);
    // WndWorld::OnDraw calls the singleton dialog renderer, immediately before
    // positioning the native caption at 184/768 of the client height.
    const DWORD site=image.find("57 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 47 3C 2B 47 34 69 C8 B8 00 00 00");
    // The vendor-only loop reads its CPtrArray separately from expiring chat.
    // Verify the CUSTOMTEXT owner and CObj cull-state fields used by that loop.
    const DWORD loop=image.find("A1 ?? ?? ?? ?? 33 C9 89 8D 0C F6 FF FF 85 C0 0F 8E ?? ?? ?? ?? 85 C9 0F 88 ?? ?? ?? ?? 3B C8 0F 8D ?? ?? ?? ?? A1 ?? ?? ?? ?? 6A 00 8B 34 88");
    if(!site || !loop || !image.bytes(loop+70,"8B 7E 78 83 BF B8 02 00 00 02"))return {};
    const DWORD render=DWORD(site+11+int32_t(image.value(site+7)));
    if(loop<render || loop-render>8192 || !image.bytes(render,"55 8B EC 6A FF 68 ?? ?? ?? ?? 64 A1 00 00 00 00 50 81 EC 38 0A 00 00"))return {};
    const DWORD size=image.relative(image.value(loop+1)),data=image.relative(image.value(loop+38));
    if(!size || !data || size!=data+4 || !image.section(data,8,IMAGE_SCN_MEM_READ|IMAGE_SCN_MEM_WRITE))return {};
    auto *base=reinterpret_cast<unsigned char *>(module);
    return {base+site+6,reinterpret_cast<Render>(base+render),reinterpret_cast<void ***>(base+data),
            reinterpret_cast<int *>(base+size),player};
}
struct EffectsBinding {
    std::array<unsigned char *,2> calls{};
    Render render=nullptr;
    int *decorative=nullptr,*skills=nullptr;
    unsigned char *sfxCall=nullptr;
    Resolve resolve=nullptr;
    void *ctrlMap=nullptr;
    explicit operator bool() const { return calls[0]&&calls[1]&&render&&decorative&&skills; }
    bool owners() const { return bool(*this)&&sfxCall&&resolve&&ctrlMap; }
};
EffectsBinding discoverEffects() {
    const auto module=native_patch::image();
    if((native_binding::cached.module!=module||!native_binding::cached.valid)&&!native_binding::prepare(module))return {};
    client_detail::Image scan(module);
    // Both world-render paths call the same RenderObject method. Hook the calls,
    // leaving the application/environment vtable and simulation dispatch alone.
    const DWORD a=scan.find("FF 75 B4 8B CF E8 ?? ?? ?? ?? 8B 4D FC 5F 5E 33 CD 5B");
    const DWORD b=scan.find("FF 74 24 1C 8B CE E8 ?? ?? ?? ?? 8B 46 ?? 89 44 24 38 E8");
    const DWORD flags=scan.find("83 3D ?? ?? ?? ?? 00 74 09 83 BE E8 05 00 00 00 74 12 83 3D ?? ?? ?? ?? 00 74 49 83 BE E8 05 00 00 00 74 40");
    if(!a||!b||!flags)return {};
    const DWORD render=DWORD(a+10+int32_t(scan.value(a+6)));
    if(render!=DWORD(b+11+int32_t(scan.value(b+7))) || flags<render || flags-render>8192 ||
       !scan.bytes(render,"53 8B DC 83 EC 08 83 E4 F8 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 6A FF") ||
       // Supported client rebuilds use either local-stack size; the guarded
       // thiscall entry, both callers and all accessed fields are identical.
       !(scan.bytes(render+37,"81 EC 68 02 00 00") || scan.bytes(render+37,"81 EC 60 02 00 00")) ||
       !scan.bytes(flags+0x5b,"83 B9 1C 03 00 00 00 75 29"))return {};
    // A rebuild can move the device. Both the caller and the native draw
    // must use the same positive, aligned disp8 in this render routine.
    const DWORD draw=scan.find("8B 85 ?? ?? ?? ?? 8B CE FF 70 ?? 8B 06 FF 50 24 47 3B 3D");
    const DWORD device=scan.value(b+13)&255;
    if(!draw || draw<render || draw-render>=8192 || !device || device>=128 ||
       device%sizeof(DWORD) || (scan.value(draw+10)&255)!=device)return {};
    const DWORD decorative=scan.relative(scan.value(flags+2)),skills=scan.relative(scan.value(flags+20));
    if(!decorative || skills!=decorative+4 || !scan.section(decorative,8,IMAGE_SCN_MEM_READ|IMAGE_SCN_MEM_WRITE))return {};
    auto *base=reinterpret_cast<unsigned char *>(module);
    EffectsBinding result{{base+a+5,base+b+6},reinterpret_cast<Render>(base+render),
            reinterpret_cast<int *>(base+decorative),reinterpret_cast<int *>(base+skills)};
    // Replace only the complete five-byte virtual render dispatch. ECX and
    // the device argument have already been set by the native SFX-only loop.
    // Native pet movement distinguishes egg/system pets (9) and following
    // pets (5) through CObj::m_dwAIInterface, not a model-name/asset heuristic.
    const DWORD egg=scan.find("83 BE 8C 01 00 00 09 75 66 8B 86 88 01 00 00 85 C0 74 5C 8D 4D F8");
    const DWORD pet=scan.find("83 BE 1C 03 00 00 00 75 60 83 BE 8C 01 00 00 05 75 57 8D 45 F8 B9 ?? ?? ?? ?? 50 FF B6 ?? ?? 00 00 E8");
    auto *resolve=native_binding::cached.address(0x2d7180),*map=native_binding::cached.address(0x86c12c);
    // Only the client reads the owner ID here. The mod reads the validated
    // AI/player fields and requires the same resolver and map as the client.
    const DWORD ownerId=pet?scan.value(pet+29):0;
    if(egg && pet>egg && pet-egg<512 && ownerId==0x340+native_binding::cached.layout.action-0x324 && resolve && map &&
       base+DWORD(pet+38+int32_t(scan.value(pet+34)))==resolve &&
       reinterpret_cast<uintptr_t>(map)==scan.value(pet+22)) {
        result.sfxCall=base+draw+11;result.resolve=reinterpret_cast<Resolve>(resolve);result.ctrlMap=map;
    }
    return result;
}
enum class Owner { Unknown,Other,Player,Pet };
void *resolveActor(const EffectsBinding &binding,uint32_t id) {
    void *actor=nullptr;
    if(id==UINT32_MAX || !binding.resolve || !binding.ctrlMap ||
       !binding.resolve(binding.ctrlMap,id,&actor) || !actor || (field<DWORD>(actor,4)&1u))return nullptr;
    return actor;
}
Owner owner(const void *object) {
    if(!object)return Owner::Unknown;
    auto *actor=const_cast<void *>(object);
    if(field<DWORD>(actor,0x170)!=5)return Owner::Other;
    if(field<int>(actor,0x31c))return Owner::Player;
    const auto ai=field<DWORD>(actor,0x18c);
    return ai==5 || ai==9 ? Owner::Pet : Owner::Other;
}
bool hideSfx(const EffectsBinding &binding,const Settings &settings,void *effect,void *player=nullptr,bool actors=false,const float *ranges=nullptr,int quality=-1,DWORD peaceful=actor_visibility::legacyPeaceful) {
    if(!effect || !binding.owners() || field<DWORD>(effect,0x170)!=3)return false;
    if(!settings.hidePetEffects && !settings.hideDecorativeEffects && !settings.hideSkillEffects &&
       !(actors&&actor_visibility::changed(settings)))return false;
    auto *actor=resolveActor(binding,field<uint32_t>(effect,0x5f8));
    // Detached/retargeted effects can retain a destination after their source
    // is unavailable. A valid monster source must not become a player effect.
    if(!actor)actor=resolveActor(binding,field<uint32_t>(effect,0x5fc));
    if(actors && !actor_visibility::visible(settings,actor,player,ranges,quality,peaceful))return true;
    const auto kind=owner(actor);
    if(kind==Owner::Pet)return settings.hidePetEffects;
    if(kind!=Owner::Player)return false;
    return field<int>(effect,0x5e8)?settings.hideSkillEffects:settings.hideDecorativeEffects;
}
// Set only after the current main view has accepted the replacement pass.
// The key is an identity token. No client world pointer is dereferenced.
struct WindView {
    const Optimization *owner = nullptr;
    uintptr_t world = 0;
};
thread_local WindView windView;

bool placedWind(void *object) {
    if (!object || !windView.world || field<uintptr_t>(object,0x16c) != windView.world) return false;
    const DWORD type = field<DWORD>(object,0x170), index = field<DWORD>(object,0x174);
    if (type == 3 && index == 1942)
        return desert_wind::placed(desert_wind::bahara, field<float>(object,0x160),
                                   field<float>(object,0x164), field<float>(object,0x168));
    if (type == 0 && index == 576)
        return desert_wind::placed(desert_wind::darkon, field<float>(object,0x160),
                                   field<float>(object,0x164), field<float>(object,0x168));
    return false;
}
struct EffectContext {
    const EffectsBinding &binding;
    const Settings &settings;
    void *player=nullptr;
    bool actors=false;
    const float *ranges=nullptr;
    int quality=-1;
    DWORD peaceful;
};
thread_local const EffectContext *effectContext=nullptr;
bool replacingWind() {
    return windView.world && effectContext && effectContext->settings.replaces(Settings::Weather::Sand);
}
struct OwnerScope {
    const EffectContext *previous=effectContext;
    EffectContext context;
    OwnerScope(const EffectsBinding &binding,const Settings &settings,void *player=nullptr,bool actors=false,const float *ranges=nullptr,int quality=-1,DWORD peaceful=actor_visibility::legacyPeaceful):
        context{binding,settings,player,actors,ranges,quality,peaceful} { effectContext=&context; }
    ~OwnerScope(){effectContext=previous;}
};
void __fastcall sfxRenderHook(void *effect,void *,void *device) {
    fphase::Scope phase(fphase::Effects);
#ifdef FENB_FRAME_PROFILE
    frame_profile::Scope time(frame_profile::Effects);
#endif
    if(replacingWind() && placedWind(effect))return;
    if(effectContext && hideSfx(effectContext->binding,effectContext->settings,effect,effectContext->player,effectContext->actors,effectContext->ranges,effectContext->quality,effectContext->peaceful))return;
    auto *table=field<void **>(effect,0);
    reinterpret_cast<Render>(table[9])(effect,device);
}
struct EffectsScope {
    int *decorative=nullptr,*skills=nullptr;
    int previousDecorative=0,previousSkills=0;
    EffectsScope(EffectsBinding binding,const Settings &settings) {
        if(!binding)return;
        if(settings.hideDecorativeEffects){decorative=binding.decorative;previousDecorative=*decorative;*decorative=1;}
        if(settings.hideSkillEffects){skills=binding.skills;previousSkills=*skills;*skills=1;}
    }
    ~EffectsScope(){if(skills)*skills=previousSkills;if(decorative)*decorative=previousDecorative;}
};
using Compare=int(__cdecl *)(const void *,const void *);
using Sort=void(__cdecl *)(void *,size_t,size_t,Compare);
struct ActorBinding {
    unsigned char *sortCall=nullptr;
    Sort sort=nullptr;
    Compare compare=nullptr;
    void **data=nullptr,**player=nullptr;
    int *size=nullptr;
    const float *distances=nullptr;
    unsigned char *distanceCompare=nullptr;
    const int *distanceQuality=nullptr;
    DWORD peaceful=0;
    bool filters() const { return bool(*this)&&peaceful!=0; }
    explicit operator bool() const { return sortCall&&sort&&compare&&data&&player&&size&&distances&&distanceCompare&&distanceQuality; }
    float maximum() const { return distances?*std::max_element(distances,distances+12):400.f; }
};
DWORD findInside(const client_detail::Image &scan,DWORD start,DWORD length,const char *pattern) {
    if(!start || !length || length>8192 || !scan.section(start,length,IMAGE_SCN_MEM_EXECUTE))return 0;
    std::vector<unsigned char> code(length);if(!scan.read(start,code.data(),code.size()))return 0;
    std::istringstream input(pattern);std::string token;std::vector<int> bytes;
    while(input>>token)bytes.push_back(token=="??"?-1:std::stoi(token,nullptr,16));
    if(bytes.empty()||bytes.size()>code.size())return 0;
    DWORD result=0;
    for(size_t i=0;i+bytes.size()<=code.size();++i) {
        size_t j=0;while(j<bytes.size()&&(bytes[j]<0||code[i+j]==bytes[j]))++j;
        if(j==bytes.size()){if(result)return 0;result=start+DWORD(i);}
    }
    return result;
}
// Only the visibility filters need this field. Verify the small predicate
// against independent inlined checks guarded by the same IsPlayer test.
DWORD peacefulField(const client_detail::Image &scan) {
    const auto predicate=scan.find("33 C0 83 B9 ?? ?? 00 00 01 0F 94 C0 C3 CC CC CC");
    const auto a=scan.find("83 BE 1C 03 00 00 00 75 ?? 83 BE ?? ?? 00 00 01 0F 85");
    const auto b=scan.find("83 BE 1C 03 00 00 00 75 ?? 83 BE ?? ?? 00 00 01 75 ?? 8D 86");
    if(!predicate||!a||!b)return 0;
    const DWORD offset=scan.value(predicate+4);
    if(offset<0x600 || offset>=0x800 || offset%sizeof(DWORD) ||
       scan.value(a+11)!=offset || scan.value(b+11)!=offset)return 0;
    return offset;
}
ActorBinding discoverActors(const EffectsBinding &effects) {
    if(!FENB_NATIVE_X86_ASM)return {};
    if(!effects)return {};
    const auto module=native_patch::image();auto *base=reinterpret_cast<unsigned char *>(module);
    client_detail::Image scan(module);
    const DWORD render=DWORD(reinterpret_cast<unsigned char *>(effects.render)-base);
    DWORD limit=findInside(scan,render,8192,"81 3D ?? ?? ?? ?? 88 13 00 00 0F 8D ?? ?? ?? ?? 8B 86 78 01 00 00");
    if(!limit)limit=findInside(scan,render,8192,"81 3D ?? ?? ?? ?? 88 13 00 00 C7 86 B8 02 00 00 00 00 00 00 0F 8D ?? ?? ?? ?? 8B 86 78 01 00 00");
    const DWORD sort=findInside(scan,limit,512,"6A 04 FF 35 ?? ?? ?? ?? 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 35 ?? ?? ?? ?? 83 C4 10 33 D2 85 F6");
    const DWORD publish=sort?findInside(scan,sort+18,64,"8B 04 95 ?? ?? ?? ?? 8D 0C 95 ?? ?? ?? ?? 42 89 88 94 01 00 00 3B D6 7C E7"):0;
    const DWORD distanceCheck=findInside(scan,render,8192,"D1 E9 83 E1 03 8D 04 81 0F 2F 04 85 ?? ?? ?? ?? 0F 86");
    const DWORD distances=distanceCheck?scan.relative(scan.value(distanceCheck+12)):0;
    const DWORD quality=distanceCheck?scan.relative(scan.value(distanceCheck-4)):0;
    // At this exact instruction ESI is the object, EAX the 3x4 table index,
    // and XMM0 the camera distance just published to CObj::m_fDist.
    if(!distanceCheck || !scan.bytes(distanceCheck-58,"F3 0F 11 86 CC 02 00 00") ||
       !scan.bytes(distanceCheck-24,"8B 86 78 01 00 00 8B 80 90 00 00 00 0F B6 88 81 00 00 00 A1"))return {};
    if(sort<render || sort-render>8192 || !limit || limit<render || limit>=sort || sort-limit>512 ||
       !scan.bytes(sort-5,"68") || publish<=sort || publish-sort>64 ||
       !distances || !scan.section(distances,12*sizeof(float),IMAGE_SCN_MEM_READ,IMAGE_SCN_MEM_EXECUTE) ||
       !quality || !scan.section(quality,sizeof(int),IMAGE_SCN_MEM_READ|IMAGE_SCN_MEM_WRITE))return {};
    std::array<float,12> ranges{};
    if(!scan.read(distances,ranges.data(),sizeof(ranges)) ||
       std::any_of(ranges.begin(),ranges.end(),[](float value){return !std::isfinite(value)||value<1||value>1000;}))return {};
    const DWORD count=scan.relative(scan.value(sort+4)),data=scan.relative(scan.value(sort+9));
    const DWORD target=DWORD(sort+18+int32_t(scan.value(sort+14))),compare=scan.relative(scan.value(sort-4));
    if(!data || !count || !compare || scan.relative(scan.value(limit+2))!=count ||
       scan.relative(scan.value(sort+20))!=count || scan.relative(scan.value(publish+3))!=data ||
       scan.relative(scan.value(publish+10))!=data ||
       !scan.section(data,5000*sizeof(void *),IMAGE_SCN_MEM_READ|IMAGE_SCN_MEM_WRITE) ||
       !scan.section(count,sizeof(int),IMAGE_SCN_MEM_READ|IMAGE_SCN_MEM_WRITE) ||
       !scan.bytes(compare,"55 8B EC 8B 45 08 8B 08 8B 45 0C 8B 00 F3 0F 10 80 CC 02 00 00") ||
       !scan.bytes(target,"8B FF 55 8B EC 81 EC 18 01 00 00 A1 ?? ?? ?? ?? 33 C5 89 45 FC 8B 45 08"))return {};
    return {base+sort+13,reinterpret_cast<Sort>(base+target),reinterpret_cast<Compare>(base+compare),
        reinterpret_cast<void **>(base+data),reinterpret_cast<void **>(native_binding::cached.address(0x842168)),
        reinterpret_cast<int *>(base+count),reinterpret_cast<const float *>(base+distances),base+distanceCheck+8,reinterpret_cast<const int *>(base+quality),
        effects.owners()?peacefulField(scan):0};
}
struct Filter {
    Binding binding;
    void **original=nullptr;
    int count=0;
    std::array<void *,4096> visible{};
    Filter(Binding b,const Settings &s,bool actors=false,const float *ranges=nullptr,int quality=-1,DWORD peaceful=actor_visibility::legacyPeaceful):binding(b) {
        if(!b || (!s.limitShopSigns&&!(actors&&actor_visibility::changed(s))) ||
           !*b.player || *b.size<0 || *b.size>4096 || (*b.size&&!*b.data))return;
        auto *player=*b.player;
        const auto *eye=reinterpret_cast<const float *>(static_cast<unsigned char *>(player)+0x160);
        const bool range=s.limitShopSigns&&std::isfinite(eye[0])&&std::isfinite(eye[1])&&std::isfinite(eye[2]);
        const double radius2=double(s.shopSignDistance)*s.shopSignDistance;
        size_t visibleCount=0;
        for(int i=0;i<*b.size;++i) {
            auto *text=(*b.data)[i];
            auto *object=text?field<void *>(text,0x78):nullptr;
            bool keep=true;
            if(object && object!=player) {
                if(actors)keep=actor_visibility::visible(s,object,player,ranges,quality,peaceful);
                if(range&&keep) {
                const auto *p=reinterpret_cast<const float *>(static_cast<unsigned char *>(object)+0x160);
                const double x=double(p[0])-eye[0],y=double(p[1])-eye[1],z=double(p[2])-eye[2];
                const double distance=x*x+y*y+z*z;
                keep=!std::isfinite(distance)||distance<=radius2;
                }
            }
            if(keep)visible[visibleCount++]=text;
        }
        if(visibleCount==size_t(*b.size))return;
        original=*b.data;count=*b.size;
        *b.data=visible.data();*b.size=int(visibleCount);
    }
    ~Filter() { if(original){*binding.data=original;*binding.size=count;} }
};
#ifdef FENB_ENGINE_OPTIMIZATIONS
#include "performance/scene_timing.inc"
#endif
struct State {
#ifdef FENB_ENGINE_OPTIMIZATIONS
    SceneTiming timing;
#endif
    Binding binding=discover();
    EffectsBinding effects=discoverEffects();
    ActorBinding actors=binding?discoverActors(effects):ActorBinding{};
    State() {
        if(actors)render_pose::control.binding=render_pose::discover();
    }
    native_patch::Set patches,effectPatches;
    std::recursive_mutex mutex;
    std::map<const Optimization *,Settings> owners;
    DWORD thread=0;
    bool installed=false,rendering=false,effectsInstalled=false,effectsRendering=false,filtersInstalled=false,modelsInstalled=false;
#ifdef FENB_FRAME_PROFILE
    bool tracing=false;
#endif
};
State &state() { static State value;return value; }
#ifdef FENB_ENGINE_OPTIMIZATIONS
void __fastcall timeDraw(void* world,void*,void* font){
    fphase::Scope scope(fphase::Gather);
    state().timing.draw(world,font);
}
void __cdecl timeSort(void* obj,size_t n,size_t width,Compare compare){
    fphase::Scope scope(fphase::Sort);
    fphase::add(fphase::SortItems,DWORD(n));
    state().timing.sort(obj,n,width,compare);
}
void SceneTiming::update(bool enable){
    if(!enable){
        if(connected){sortHook.clear();drawHooks.clear();connected=sorted=false;}
        attempted=false;return;
    }
    if(connected||attempted)return;
    attempted=true;
    if(!draw&&!locate(native_patch::image()))return;
    auto add=[](native_patch::Set& set,unsigned char* at,void* orig,void* probe){
        unsigned char before[5];std::memcpy(before,at,sizeof before);
        DWORD disp;std::memcpy(&disp,before+1,4);
        return before[0]==0xe8&&uintptr_t(at)+5+disp==uintptr_t(orig)&&set.call(at,before,probe);
    };
    for(auto at:calls)if(!add(drawHooks,at,reinterpret_cast<void*>(draw),reinterpret_cast<void*>(&timeDraw))){
        drawHooks.clear();return;
    }
    if(!(connected=drawHooks.apply())){drawHooks.clear();return;}
    if(sort&&add(sortHook,sortSite,reinterpret_cast<void*>(sort),reinterpret_cast<void*>(&timeSort)))
        sorted=sortHook.apply();
    if(!sorted)sortHook.clear();
}
#endif
Settings combined(const std::map<const Optimization *,Settings> &owners) {
    Settings result;
    const auto distance=[](float &value,float next){if(next>0)value=value>0?std::min(value,next):next;};
    const auto percent=[](float &value,float next){if(next!=100)value=value!=100?std::min(value,next):next;};
    for(const auto &[key,s]:owners) {
        result.weatherFX|=s.replaces(Settings::Weather::Sand);
        result.multithreadedAnimation|=s.multithreadedAnimation;
        if(s.limitShopSigns){result.shopSignDistance=result.limitShopSigns?std::min(result.shopSignDistance,s.shopSignDistance):s.shopSignDistance;result.limitShopSigns=true;}
        result.hideDecorativeEffects|=s.hideDecorativeEffects;result.hideSkillEffects|=s.hideSkillEffects;result.hidePetEffects|=s.hidePetEffects;
        result.renderPlayers&=s.renderPlayers;result.renderMonsters&=s.renderMonsters;result.renderPets&=s.renderPets;
        distance(result.playerDrawDistance,s.playerDrawDistance);distance(result.monsterDrawDistance,s.monsterDrawDistance);distance(result.petDrawDistance,s.petDrawDistance);
        percent(result.playerDrawPercent,s.playerDrawPercent);percent(result.monsterDrawPercent,s.monsterDrawPercent);percent(result.petDrawPercent,s.petDrawPercent);
    }
    return result;
}
uint32_t __fastcall actorDistanceHook(void *object,unsigned index) {
    const float native=state().actors.distances[index];
    const float limit=effectContext&&effectContext->actors ?
        actor_visibility::cullDistance(effectContext->settings,object,effectContext->player,native,effectContext->peaceful):native;
    uint32_t bits;std::memcpy(&bits,&limit,sizeof(bits));return bits;
}
#if FENB_NATIVE_X86_ASM
// Replace the complete eight-byte COMISS. Retain all live integer/SSE
// registers and reproduce its flags for the untouched native JBE.
__declspec(naked) void actorDistanceThunk() {
    __asm {
        pushad
        mov ebp,esp
        and esp,-16
        sub esp,144
        movups [esp],xmm0
        movups [esp+16],xmm1
        movups [esp+32],xmm2
        movups [esp+48],xmm3
        movups [esp+64],xmm4
        movups [esp+80],xmm5
        movups [esp+96],xmm6
        movups [esp+112],xmm7
        mov ecx,esi
        mov edx,eax
        call actorDistanceHook
        mov [esp+128],eax
        movups xmm0,[esp]
        movups xmm1,[esp+16]
        movups xmm2,[esp+32]
        movups xmm3,[esp+48]
        movups xmm4,[esp+64]
        movups xmm5,[esp+80]
        movups xmm6,[esp+96]
        movups xmm7,[esp+112]
        comiss xmm0,[esp+128]
        mov esp,ebp
        popad
        ret
    }
}
#endif
bool patchActorDistance(native_patch::Set &patches,const ActorBinding &actors) {
#if FENB_NATIVE_X86_ASM
    unsigned char expected[8]={0x0f,0x2f,0x04,0x85};
    const auto table=reinterpret_cast<uintptr_t>(actors.distances);
    std::memcpy(expected+4,&table,4);
    unsigned char replacement[8]={0xe8,0,0,0,0,0x90,0x90,0x90};
    const uint32_t offset=uint32_t(reinterpret_cast<uintptr_t>(&actorDistanceThunk)-reinterpret_cast<uintptr_t>(actors.distanceCompare)-5);
    std::memcpy(replacement+1,&offset,4);
    return patches.add(actors.distanceCompare,expected,replacement,sizeof(expected));
#else
    return false;
#endif
}
void __cdecl actorSortHook(void *objects,size_t count,size_t stride,Compare compare) {
    fphase::Scope phase(fphase::Sort);fphase::add(fphase::SortItems,DWORD(count));
    const auto &binding=state().actors;
    const bool wind=replacingWind();
    if(effectContext&&(effectContext->actors||wind)&&objects==binding.data&&stride==sizeof(void *)&&
       count<=5000&&*binding.size==int(count)&&compare==binding.compare) {
        // Static Darkon emitters are in the sorted object list, outside the SFX loop.
        if(wind)count=std::remove_if(binding.data,binding.data+count,placedWind)-binding.data;
        if(effectContext->actors)
            count=actor_visibility::compact(binding.data,count,effectContext->settings,effectContext->player,effectContext->ranges,effectContext->quality,effectContext->peaceful);
        *binding.size=int(count);
    }
#ifdef FENB_FRAME_PROFILE
    frame_profile::sorted(count);
    { frame_profile::Scope time(frame_profile::Sort);
      binding.sort(objects,count,stride,compare); }
#else
    binding.sort(objects,count,stride,compare);
#endif
#if FENB_NATIVE_X86_ASM
    auto &poses=render_pose::control;
    if(poses.active() && objects==binding.data && stride==sizeof(void *) && count<=5000 &&
       *binding.size==int(count) && compare==binding.compare)
        poses.batch.prepare(binding.data,count,poses.binding.table,&render_pose::sampleNative);
#endif
}
void __fastcall renderHook(void *dialog,void *,void *render2D) {
    fphase::Scope phase(fphase::Signs);
#ifdef FENB_FRAME_PROFILE
    frame_profile::Scope time(frame_profile::Signs);
#endif
    auto &shared=state();
    Settings settings;
    bool filter=false;
    {
        std::lock_guard lock(shared.mutex);
        settings=combined(shared.owners);
        filter=!shared.rendering && shared.thread==GetCurrentThreadId()&&
            (settings.limitShopSigns||(shared.actors.filters()&&actor_visibility::changed(settings)));
        if(filter)shared.rendering=true;
    }
    if(filter) {
        { Filter scope(shared.binding,settings,shared.actors.filters(),shared.actors.distances,shared.actors?*shared.actors.distanceQuality:-1,shared.actors.peaceful);shared.binding.render(dialog,render2D); }
        std::lock_guard lock(shared.mutex);shared.rendering=false;
    } else shared.binding.render(dialog,render2D);
}
void __fastcall effectsHook(void *world,void *,void *font) {
    fphase::Scope phase(fphase::Gather);
#ifdef FENB_FRAME_PROFILE
    frame_profile::Scope time(frame_profile::Gather);
#endif
    auto &shared=state();Settings settings;bool apply=false;
    {
        std::lock_guard lock(shared.mutex);
        settings=combined(shared.owners);
        apply=!shared.effectsRendering&&shared.thread==GetCurrentThreadId()&&
            (settings.replaces(Settings::Weather::Sand)||settings.hideDecorativeEffects||settings.hideSkillEffects||settings.hidePetEffects||(shared.actors.filters()&&actor_visibility::changed(settings)));
        if(apply)shared.effectsRendering=true;
    }
    auto &poses=render_pose::control;
    const bool prepare=poses.installed && !poses.rendering && poses.owner==GetCurrentThreadId();
    if(prepare)poses.rendering=true;
    if(apply) {
        {EffectsScope scope(shared.effects,settings);OwnerScope owners(shared.effects,settings,
            shared.actors?*shared.actors.player:nullptr,shared.actors.filters(),shared.actors.distances,shared.actors?*shared.actors.distanceQuality:-1,shared.actors.peaceful);shared.effects.render(world,font);}
        std::lock_guard lock(shared.mutex);shared.effectsRendering=false;
    } else shared.effects.render(world,font);
    if(prepare) {
        // Join before leaving RenderObject. Only owned results survive for
        // subsequent validated passes until Present or the next render list.
        poses.batch.finish();
        poses.rendering=false;
    }
}
}
void Optimization::setWindWorld(uint64_t worldKey) {
    auto &view = optimization_detail::windView;
    if (uint32_t(worldKey) == 1 && (worldKey >> 32))
        view = {this, uintptr_t(worldKey >> 32)};
    else if (view.owner == this)
        view = {};
}
Optimization::~Optimization() {
    setWindWorld(0);
#ifdef FENB_FRAME_PROFILE
    profiling=false;
#endif
    Settings disabled;update(disabled);
}
bool Optimization::supported() { return bool(optimization_detail::state().binding); }
bool Optimization::animationSupported() {
    auto &s=optimization_detail::state();
    return s.actors && render_pose::control.binding && !render_pose::control.rejected;
}
void Optimization::finishAnimations() {
    auto &c=render_pose::control;
    if(!c.installed || c.owner!=GetCurrentThreadId())return;
    c.end();
#ifdef FENB_POSE_PROFILE
    if(c.available() && !c.validating) {
        if(!c.profiled) {
            c.profiled=true;
            render_pose::profile.begin();
        } else render_pose::profile.finishFrame();
    }
#endif
#ifdef FENB_DIAGNOSTICS
    c.batch.stats.report();
#endif
}
bool Optimization::effectsSupported() { return bool(optimization_detail::state().effects); }
bool Optimization::petEffectsSupported() { return optimization_detail::state().effects.owners(); }
bool Optimization::actorVisibilitySupported() { return optimization_detail::state().actors.filters(); }
float Optimization::actorDistanceMaximum() { return optimization_detail::state().actors.maximum(); }
void Optimization::update(const Settings &settings, bool forceAnimation) {
    // Native visibility and effect filters have their own switches, independent of graphics.
#ifdef FENB_ENGINE_OPTIMIZATIONS
    const bool parallelAnimation=forceAnimation;
#else
    const bool parallelAnimation=forceAnimation||settings.multithreadedAnimation;
#endif
    auto &s=optimization_detail::state();if(!s.binding&&!s.effects)return;
    std::lock_guard lock(s.mutex);
    if((parallelAnimation&&animationSupported())||(settings.limitShopSigns&&s.binding)||((settings.hideDecorativeEffects||settings.hideSkillEffects)&&s.effects)||
       (settings.replaces(Settings::Weather::Sand)&&(s.effects.owners()||s.actors))||
       (settings.hidePetEffects&&s.effects.owners())||(s.actors.filters()&&actor_visibility::changed(settings)))
    {
        auto &owner=s.owners[this];
        owner=settings;
        owner.multithreadedAnimation = parallelAnimation;
    }
    else s.owners.erase(this);
    const auto merged=optimization_detail::combined(s.owners);
    const bool models=s.actors.filters()&&actor_visibility::changed(merged);
#ifdef FENB_FRAME_PROFILE
    const bool trace=profiling && frame_profile::active;
#else
    constexpr bool trace=false;
#endif
    // A validated sign renderer can time the original call without filtering.
#ifdef FENB_ENGINE_OPTIMIZATIONS
    const bool shops=merged.limitShopSigns||models||trace||parallelAnimation;
#else
    const bool shops=merged.limitShopSigns||models||trace;
#endif
    auto &poses=render_pose::control;
    const bool animation=merged.multithreadedAnimation&&animationSupported();
    if(!animation)poses.disable();
    const bool filters=merged.replaces(Settings::Weather::Sand)||merged.hideDecorativeEffects||merged.hideSkillEffects||merged.hidePetEffects||models;
    const bool effects=animation||filters||trace;
#ifdef FENB_ENGINE_OPTIMIZATIONS
    // A compatible render list does not guarantee ownership of the pose
    // callbacks. Keep the timing-only route when the other worker owns them.
    const bool timeOnly=parallelAnimation&&(!s.effects||!effects);
    if(!timeOnly)s.timing.update(false);
#endif
    // Animation alone needs the existing sort and world boundaries, but
    // must not redirect either the culling comparison or SFX dispatch.
    bool refresh=filters!=s.filtersInstalled||models!=s.modelsInstalled;
#ifdef FENB_FRAME_PROFILE
    refresh|=s.tracing!=trace;
#endif
    if(s.effectsInstalled && refresh && !s.effectsRendering && !poses.rendering) {
        s.effectPatches.clear();
        s.effectsInstalled=false;
    }
    if(shops&&s.binding) {
        if(!s.installed) {
            unsigned char expected[5];std::memcpy(expected,s.binding.call,5);
            int32_t displacement=0;std::memcpy(&displacement,expected+1,4);
            const bool original=expected[0]==0xe8&&reinterpret_cast<uintptr_t>(s.binding.call)+5+displacement==reinterpret_cast<uintptr_t>(s.binding.render);
            if(original&&s.patches.call(s.binding.call,expected,reinterpret_cast<void *>(&optimization_detail::renderHook))&&s.patches.apply()) {
                s.installed=true;s.thread=GetCurrentThreadId();
            } else s.patches.clear();
        }
    }
    if(s.installed&&!shops&&!s.rendering){s.patches.clear();s.installed=false;}
    if(effects&&s.effects&&!s.effectsInstalled) {
        bool valid=true;
        for(auto *call:s.effects.calls) {
            unsigned char expected[5];std::memcpy(expected,call,5);
            int32_t displacement=0;std::memcpy(&displacement,expected+1,4);
            valid=valid&&expected[0]==0xe8&&reinterpret_cast<uintptr_t>(call)+5+displacement==reinterpret_cast<uintptr_t>(s.effects.render);
            if(!valid||!s.effectPatches.call(call,expected,reinterpret_cast<void *>(&optimization_detail::effectsHook))){valid=false;break;}
        }
        if(valid&&(filters||trace)&&s.effects.owners()) {
            const unsigned char expected[5]={0x8b,0x06,0xff,0x50,0x24};
            valid=s.effectPatches.call(s.effects.sfxCall,expected,reinterpret_cast<void *>(&optimization_detail::sfxRenderHook));
        }
        if(valid&&s.actors) {
            unsigned char expected[5];std::memcpy(expected,s.actors.sortCall,5);
            int32_t displacement=0;std::memcpy(&displacement,expected+1,4);
            valid=expected[0]==0xe8&&reinterpret_cast<uintptr_t>(s.actors.sortCall)+5+displacement==reinterpret_cast<uintptr_t>(s.actors.sort)&&
                s.effectPatches.call(s.actors.sortCall,expected,reinterpret_cast<void *>(&optimization_detail::actorSortHook))&&
                (!models||optimization_detail::patchActorDistance(s.effectPatches,s.actors));
        }
        if(valid&&s.effectPatches.apply()){
            s.effectsInstalled=true;s.filtersInstalled=filters;s.modelsInstalled=models;s.thread=GetCurrentThreadId();
#ifdef FENB_FRAME_PROFILE
            s.tracing=trace;
#endif
        }
        else s.effectPatches.clear();
    }
    if(animation && (!s.effectsInstalled || (!poses.installed && !poses.enable()))) {
        poses.rejected=true;
        Log("Animation optimization: render bindings unavailable, keeping original calls.");
    }
    if(s.effectsInstalled&&!effects&&!s.effectsRendering&&!poses.rendering){s.effectPatches.clear();s.effectsInstalled=false;}
#ifdef FENB_ENGINE_OPTIMIZATIONS
    if(timeOnly&&!s.effectsInstalled)s.timing.update(true);
#endif
}
