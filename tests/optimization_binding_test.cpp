#include "optimization.cpp"
#include "native_hybrid.hpp"
#include <cstdio>
#include <cstdlib>
void Log(const char *) {}
#ifdef FENB_ENGINE_OPTIMIZATIONS
// This fixture verifies bindings and patch lifetime without executing client callbacks.
void performance::observeAnimation(void *,void *,void *) noexcept { std::abort(); }
#endif
int wmain(int argc,wchar_t **argv) {
    if(argc!=2)return 2;
    HMODULE image=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    if(!image)return 3;
    native_patch::imageOverride=image;
    auto binding=optimization_detail::discover();
    if(!binding){puts("FAIL: shop-sign ABI discovery");FreeLibrary(image);return 4;}
    unsigned char before[5];std::memcpy(before,binding.call,5);
    native_patch::Set patches;
    const bool installed=patches.call(binding.call,before,reinterpret_cast<void *>(&optimization_detail::renderHook))&&patches.apply();
    patches.clear();
    const bool restored=!std::memcmp(before,binding.call,5);
    client_detail::Image scan(image);
    const DWORD loop=scan.find("8B 7E 78 83 BF B8 02 00 00 02 0F 84 ?? ?? ?? ?? 8D 85 28 F7 FF FF");
    bool rejected=false;
    if(loop) {
        auto *ownerOffset=reinterpret_cast<unsigned char *>(image)+loop+2;
        DWORD protection=0,ignored=0;
        if(VirtualProtect(ownerOffset,1,PAGE_EXECUTE_READWRITE,&protection)) {
            const auto saved=*ownerOffset;*ownerOffset^=4;
            rejected=!optimization_detail::discover();*ownerOffset=saved;
            VirtualProtect(ownerOffset,1,protection,&ignored);
        }
    }
    const bool acceptedAgain=bool(optimization_detail::discover());
    const auto effects=optimization_detail::discoverEffects();
    if(!effects){puts("FAIL: native effect-filter ABI discovery");return 5;}
    if(!effects.owners()){puts("FAIL: pet effect-owner ABI discovery");return 6;}
    const auto actors=optimization_detail::discoverActors(effects);
    if(!actors.filters()){puts("FAIL: actor render-list ABI discovery");return 7;}
    if(!std::isfinite(actors.maximum())||actors.maximum()<1||actors.maximum()>1000){puts("FAIL: native actor-distance maximum");return 8;}
    printf("Native actor draw-distance maximum: %.0f\n",actors.maximum());
    std::array<float,12> nativeRanges{};std::memcpy(nativeRanges.data(),actors.distances,sizeof(nativeRanges));
    std::array<std::array<unsigned char,5>,2> calls{};
    bool effectsInstalled=true;
    for(size_t i=0;i<2;++i){std::memcpy(calls[i].data(),effects.calls[i],5);effectsInstalled&=patches.call(effects.calls[i],calls[i].data(),reinterpret_cast<void *>(&optimization_detail::effectsHook));}
    unsigned char sfxCall[5];std::memcpy(sfxCall,effects.sfxCall,5);
    const unsigned char virtualCall[5]={0x8b,0x06,0xff,0x50,0x24};
    effectsInstalled=effectsInstalled&&!std::memcmp(sfxCall,virtualCall,5)&&
        patches.call(effects.sfxCall,virtualCall,reinterpret_cast<void *>(&optimization_detail::sfxRenderHook));
    effectsInstalled=effectsInstalled&&patches.apply();patches.clear();
    unsigned char sortCall[5];std::memcpy(sortCall,actors.sortCall,5);
    const bool actorInstalled=patches.call(actors.sortCall,sortCall,reinterpret_cast<void *>(&optimization_detail::actorSortHook))&&patches.apply();
    patches.clear();
    const bool actorRestored=!std::memcmp(sortCall,actors.sortCall,5);
    std::array<unsigned char,8> distanceCompare{};std::memcpy(distanceCompare.data(),actors.distanceCompare,8);
    const bool distanceInstalled=optimization_detail::patchActorDistance(patches,actors)&&patches.apply();
    patches.clear();
    const bool distanceRestored=!std::memcmp(distanceCompare.data(),actors.distanceCompare,8);
    printf("Actor distance comparison: installed=%d restored=%d. Native range table unchanged.\n",distanceInstalled,distanceRestored);
    bool effectsRestored=true;
    for(size_t i=0;i<2;++i)effectsRestored&=!std::memcmp(calls[i].data(),effects.calls[i],5);
    effectsRestored&=!std::memcmp(sfxCall,effects.sfxCall,5);
    const int savedDecorative=*effects.decorative,savedSkills=*effects.skills;
    Settings settings;settings.hideDecorativeEffects=settings.hideSkillEffects=true;
    {optimization_detail::EffectsScope scope(effects,settings);effectsRestored&=*effects.decorative==1&&*effects.skills==1;}
    effectsRestored&=*effects.decorative==savedDecorative&&*effects.skills==savedSkills;
    bool effectsRejected=false;
    const DWORD flags=scan.find("83 3D ?? ?? ?? ?? 00 74 09 83 BE E8 05 00 00 00 74 12 83 3D ?? ?? ?? ?? 00 74 49 83 BE E8 05 00 00 00 74 40");
    if(flags){auto *offset=reinterpret_cast<unsigned char *>(image)+flags+11;DWORD protection=0,ignored=0;if(VirtualProtect(offset,1,PAGE_EXECUTE_READWRITE,&protection)){const auto saved=*offset;*offset^=4;effectsRejected=!optimization_detail::discoverEffects();*offset=saved;VirtualProtect(offset,1,protection,&ignored);}}
    bool stackRejected=false;
    auto *stackSize=reinterpret_cast<unsigned char *>(effects.render)+39;
    DWORD protection=0,ignored=0;
    if(VirtualProtect(stackSize,1,PAGE_EXECUTE_READWRITE,&protection)) {
        const auto saved=*stackSize;*stackSize=0x58;
        stackRejected=!optimization_detail::discoverEffects();*stackSize=saved;
        VirtualProtect(stackSize,1,protection,&ignored);
    }
    // Change the disp8 of a single device read, then both. Only the
    // corroborated move may preserve the binding. Never execute client code.
    bool deviceRejected=false,deviceMoved=false;
    auto *callerDevice=effects.calls[1]+7;
    auto *drawDevice=effects.sfxCall-1;
    DWORD drawProtection=0;
    if(VirtualProtect(callerDevice,1,PAGE_EXECUTE_READWRITE,&protection)) {
        if(VirtualProtect(drawDevice,1,PAGE_EXECUTE_READWRITE,&drawProtection)) {
            const auto first=*callerDevice,second=*drawDevice;
            const auto moved=static_cast<unsigned char>(first==4?8:first-4);
            *callerDevice=moved;
            deviceRejected=!optimization_detail::discoverEffects();
            *drawDevice=moved;
            const auto both=optimization_detail::discoverEffects();
            deviceMoved=both.owners()&&both.render==effects.render&&both.sfxCall==effects.sfxCall;
            *drawDevice=second;*callerDevice=first;
            VirtualProtect(drawDevice,1,drawProtection,&ignored);
        }
        VirtualProtect(callerDevice,1,protection,&ignored);
    }
    printf("Corroborated device move=%d inconsistent move rejected=%d.\n",deviceMoved,deviceRejected);
    bool ownerGuardRejected=false;
    const DWORD pet=scan.find("83 BE 1C 03 00 00 00 75 60 83 BE 8C 01 00 00 05 75 57 8D 45 F8 B9 ?? ?? ?? ?? 50 FF B6 ?? ?? 00 00 E8");
    if(pet) {
        auto *aiField=reinterpret_cast<unsigned char *>(image)+pet+11;
        if(VirtualProtect(aiField,1,PAGE_EXECUTE_READWRITE,&protection)) {
            const auto saved=*aiField;*aiField^=4;
            const auto changed=optimization_detail::discoverEffects();
            const auto list=optimization_detail::discoverActors(changed);
            ownerGuardRejected=bool(changed)&&!changed.owners()&&list&&!list.filters()&&list.data==actors.data;*aiField=saved;
            VirtualProtect(aiField,1,protection,&ignored);
        }
    }
    bool actorGuardRejected=false;
    const DWORD peace=scan.find("33 C0 83 B9 ?? ?? 00 00 01 0F 94 C0 C3 CC CC CC");
    if(peace) {
        auto *offset=reinterpret_cast<unsigned char *>(image)+peace+4;
        if(VirtualProtect(offset,1,PAGE_EXECUTE_READWRITE,&protection)) {
            const auto saved=*offset;*offset^=4;
            const auto list=optimization_detail::discoverActors(effects);
            actorGuardRejected=list&&!list.filters()&&list.sortCall==actors.sortCall&&list.data==actors.data;*offset=saved;
            VirtualProtect(offset,1,protection,&ignored);
        }
    }
    printf("Actor render list: installed=%d restored=%d changed-NPC-field-rejected=%d. No game callback executed.\n",actorInstalled,actorRestored,actorGuardRejected);
    bool rangeGuardRejected=false;
    auto *range=const_cast<float *>(actors.distances);
    if(VirtualProtect(range,sizeof(float),PAGE_READWRITE,&protection)) {
        const float saved=*range;*range=0;
        rangeGuardRejected=!optimization_detail::discoverActors(effects);*range=saved;
        VirtualProtect(range,sizeof(float),protection,&ignored);
    }
    printf("Pet SFX dispatch: installed=%d restored=%d changed-owner-layout-rejected=%d. No game callback executed.\n",effectsInstalled,effectsRestored,ownerGuardRejected);
    const bool hybrid=native_hybrid::install();
    const bool background=hybrid&&native_background::install();
    const auto alongside=optimization_detail::discoverEffects();
    bool coexist=hybrid&&background&&alongside.owners()&&optimization_detail::discoverActors(alongside).filters();
    if(coexist) {
        Optimization option;Settings pets;pets.hidePetEffects=true;option.update(pets);
        coexist=option.supported()&&option.effectsSupported()&&option.petEffectsSupported()&&option.actorVisibilitySupported();
#ifdef FENB_FRAME_PROFILE
        frame_profile::Recorder recording;
        recording.begin(frame_profile::now(),false);
        frame_profile::active=&recording;
        option.update(pets);
        auto &profileState=optimization_detail::state();
        coexist=coexist&&profileState.tracing&&profileState.installed&&profileState.effectsInstalled;
        option.update(Settings{});
        coexist=coexist&&profileState.tracing&&!profileState.filtersInstalled&&
            profileState.effectsInstalled&&profileState.installed&&
            !std::memcmp(distanceCompare.data(),actors.distanceCompare,8);
        frame_profile::active=nullptr;
        option.update(Settings{});
        coexist=coexist&&!profileState.installed&&!profileState.effectsInstalled&&
            !std::memcmp(sortCall,actors.sortCall,5);
        option.update(pets);
#endif
        coexist=coexist&&option.actorDistanceMaximum()==actors.maximum();
        coexist=coexist&&optimization_detail::state().effectsInstalled&&native_hybrid::installed&&native_background::installed;
        coexist=coexist&&!std::memcmp(distanceCompare.data(),actors.distanceCompare,8);
        pets.renderMonsters=false;option.update(pets);
        coexist=coexist&&actors.distanceCompare[0]==0xe8;
        pets.renderMonsters=true;option.update(pets);
        coexist=coexist&&!std::memcmp(distanceCompare.data(),actors.distanceCompare,8);
        pets.hidePetEffects=false;option.update(pets);
        coexist=coexist&&!optimization_detail::state().effectsInstalled&&native_hybrid::installed&&native_background::installed;
        pets.renderPlayers=pets.renderMonsters=pets.renderPets=false;option.update(pets);
        coexist=coexist&&optimization_detail::state().effectsInstalled&&optimization_detail::state().installed&&native_hybrid::installed&&native_background::installed;
        pets=Settings{};option.update(pets);
        coexist=coexist&&!optimization_detail::state().effectsInstalled&&!optimization_detail::state().installed&&
            !std::memcmp(sortCall,actors.sortCall,5)&&native_hybrid::installed&&native_background::installed;
        pets.monsterDrawPercent=200;option.update(pets);
        coexist=coexist&&optimization_detail::state().effectsInstalled&&actors.distanceCompare[0]==0xe8&&
            !std::memcmp(actors.distances,nativeRanges.data(),sizeof(nativeRanges));
        pets=Settings{};option.update(pets);
        coexist=coexist&&!optimization_detail::state().effectsInstalled&&!optimization_detail::state().installed&&
            !std::memcmp(distanceCompare.data(),actors.distanceCompare,8);
    }
    native_background::uninstall();native_hybrid::uninstall();
    printf("Pet filters with native FPS/background hooks: installed and removed independently=%d.\n",coexist);
    printf("Native effects ABI: install=%d restored=%d changed-skill-field-rejected=%d unknown-stack-rejected=%d. No game callback executed.\n",effectsInstalled,effectsRestored,effectsRejected,stackRejected);
    native_patch::imageOverride=nullptr;FreeLibrary(image);
    printf("Shop-sign ABI: install=%d restored=%d changed-layout-rejected=%d restored-layout-accepted=%d. No game callback executed.\n",installed,restored,rejected,acceptedAgain);
    return installed&&restored&&rejected&&acceptedAgain&&effectsInstalled&&effectsRestored&&effectsRejected&&stackRejected&&deviceRejected&&deviceMoved&&ownerGuardRejected&&coexist&&actorInstalled&&actorRestored&&actorGuardRejected&&rangeGuardRejected&&distanceInstalled&&distanceRestored?0:1;
}
