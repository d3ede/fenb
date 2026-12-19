#include "native_test_abi.hpp"
#include "optimization.cpp"
#include <cassert>
#include <cstdio>
void Log(const char *) {}
namespace {
alignas(4) std::array<unsigned char,0x320> actors[5]{};
unsigned resolves=0,draws=0;
int mapToken=0,deviceToken=0;
BOOL FENB_TEST_THISCALL resolveOwner(void *map FENB_TEST_EDX,uint32_t id,void **out) {
    assert(map==&mapToken);++resolves;
    if(id<1||id>5)return FALSE;
    *out=actors[id-1].data();return TRUE;
}
void FENB_TEST_THISCALL drawEffect(void *effect FENB_TEST_EDX,void *device) { assert(effect&&device==&deviceToken);++draws; }
void layoutDiscovery() {
    // Isolate this adapter after the central profile has been validated. No
    // client files or game callbacks are needed for either world layout.
    const auto saved=native_binding::cached;
    const auto savedImage=native_patch::imageOverride;
    for(bool expanded:{false,true}) {
        auto *image=static_cast<BYTE *>(VirtualAlloc(nullptr,0x8000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        assert(image);
        auto *dos=reinterpret_cast<IMAGE_DOS_HEADER *>(image);
        dos->e_magic=IMAGE_DOS_SIGNATURE;dos->e_lfanew=0x80;
        auto *nt=reinterpret_cast<IMAGE_NT_HEADERS32 *>(image+0x80);
        nt->Signature=IMAGE_NT_SIGNATURE;nt->FileHeader.Machine=IMAGE_FILE_MACHINE_I386;
        nt->FileHeader.NumberOfSections=2;nt->FileHeader.SizeOfOptionalHeader=sizeof(IMAGE_OPTIONAL_HEADER32);
        nt->OptionalHeader.Magic=IMAGE_NT_OPTIONAL_HDR32_MAGIC;nt->OptionalHeader.SizeOfImage=0x8000;
        auto *sections=IMAGE_FIRST_SECTION(nt);
        sections[0].VirtualAddress=0x1000;sections[0].Misc.VirtualSize=0x5000;
        sections[0].Characteristics=IMAGE_SCN_MEM_READ|IMAGE_SCN_MEM_EXECUTE;
        sections[1].VirtualAddress=0x6000;sections[1].Misc.VirtualSize=0x1000;
        sections[1].Characteristics=IMAGE_SCN_MEM_READ|IMAGE_SCN_MEM_WRITE;
        auto emit=[&](DWORD at,const char *pattern) {
            std::istringstream input(pattern);std::string byte;
            while(input>>byte)image[at++]=byte=="??"?0:BYTE(std::stoi(byte,nullptr,16));
        };
        auto word=[&](DWORD at,DWORD value){std::memcpy(image+at,&value,4);};
        auto pointer=[&](DWORD at,DWORD target){word(at,DWORD(uintptr_t(image))+target);};
        auto call=[&](DWORD at,DWORD target){word(at,target-at-4);};
        emit(0x1000,"FF 75 B4 8B CF E8 ?? ?? ?? ?? 8B 4D FC 5F 5E 33 CD 5B");call(0x1006,0x2000);
        emit(0x1100,"FF 74 24 1C 8B CE E8 ?? ?? ?? ?? 8B 46 6C 89 44 24 38 E8");call(0x1107,0x2000);
        emit(0x2000,"53 8B DC 83 EC 08 83 E4 F8 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 6A FF");
        emit(0x2025,"81 EC 68 02 00 00");
        emit(0x2200,"83 3D ?? ?? ?? ?? 00 74 09 83 BE E8 05 00 00 00 74 12 83 3D ?? ?? ?? ?? 00 74 49 83 BE E8 05 00 00 00 74 40");
        pointer(0x2202,0x6000);pointer(0x2214,0x6004);
        emit(0x225b,"83 B9 1C 03 00 00 00 75 29");
        emit(0x2300,"8B 85 ?? ?? ?? ?? 8B CE FF 70 6C 8B 06 FF 50 24 47 3B 3D");
        emit(0x3000,"83 BE 8C 01 00 00 09 75 66 8B 86 88 01 00 00 85 C0 74 5C 8D 4D F8");
        emit(0x3040,"83 BE 1C 03 00 00 00 75 60 83 BE 8C 01 00 00 05 75 57 8D 45 F8 B9 ?? ?? ?? ?? 50 FF B6 40 03 00 00 E8");
        pointer(0x3056,0x6008);call(0x3062,0x4000);
        if(expanded){image[0x110d]=0x70;image[0x230a]=0x70;image[0x305d]=0x44;image[0x2027]=0x60;}
        native_binding::cached={};auto &profile=native_binding::cached;
        profile.module=reinterpret_cast<HMODULE>(image);profile.valid=true;
        profile.layout=expanded?native_binding::Expanded:native_binding::Layout{};
        auto point=[&](DWORD reference,DWORD at){
            auto first=std::begin(native_binding::catalog::specs),last=std::end(native_binding::catalog::specs);
            const auto spec=std::lower_bound(first,last,reference,[](const auto &s,DWORD value){return s.reference<value;});
            assert(spec!=last&&spec->reference==reference);profile.points[size_t(spec-first)]={at,at};
        };
        point(0x2d7180,0x4000);point(0x86c12c,0x6008);
        native_patch::imageOverride=profile.module;
        auto binding=optimization_detail::discoverEffects();
        assert(binding.owners());
        assert(binding.sfxCall==image+0x230b&&binding.calls[1]==image+0x1106);
        image[0x110d]^=4;assert(!optimization_detail::discoverEffects());image[0x110d]^=4;
        image[0x230a]^=4;assert(!optimization_detail::discoverEffects());image[0x230a]^=4;
        for(DWORD operand:{0x305du,0x3056u}){
            image[operand]^=4;binding=optimization_detail::discoverEffects();
            assert(binding&&!binding.owners());image[operand]^=4;
        }
        assert(optimization_detail::discoverEffects().owners());
        native_patch::imageOverride=nullptr;profile={};assert(VirtualFree(image,0,MEM_RELEASE));
    }
    native_binding::cached=saved;native_patch::imageOverride=savedImage;
}
}
int main() {
    layoutDiscovery();
    using namespace optimization_detail;
    alignas(4) std::array<unsigned char,0x16c> player{},nearby{},distant{},invalid{};
    field<float>(nearby.data(),0x160)=10;
    field<float>(distant.data(),0x160)=80;
    field<float>(invalid.data(),0x160)=std::numeric_limits<float>::quiet_NaN();
    alignas(4) std::array<unsigned char,0x7c> texts[4]{};
    void *objects[]={nearby.data(),distant.data(),player.data(),invalid.data()};
    void *entries[4]{};
    for(int i=0;i<4;++i){field<void *>(texts[i].data(),0x78)=objects[i];entries[i]=texts[i].data();}
    void **data=entries;int count=4;void *active=player.data();unsigned char instruction=0;
    Binding binding{&instruction,reinterpret_cast<Render>(1),&data,&count,&active};
    Settings settings;
    {Filter scope(binding,settings);assert(data==entries&&count==4);}
    settings.limitShopSigns=true;settings.shopSignDistance=40;
    {Filter scope(binding,settings);assert(data!=entries&&count==3);assert(data[0]==entries[0]&&data[1]==entries[2]&&data[2]==entries[3]);}
    assert(data==entries&&count==4);
    assert(field<float>(distant.data(),0x160)==80); // only the render list changes
    settings.shopSignDistance=100;
    {Filter scope(binding,settings);assert(data==entries&&count==4);}
    active=nullptr;
    {Filter scope(binding,settings);assert(data==entries&&count==4);}
    active=player.data();count=4097;
    {Filter scope(binding,settings);assert(data==entries&&count==4097);}
    count=4;field<float>(player.data(),0x160)=std::numeric_limits<float>::infinity();
    {Filter scope(binding,settings);assert(data==entries&&count==4);}
    for(int i=0;i<4;++i)assert(field<void *>(texts[i].data(),0x78)==objects[i]);
    int decorative=3,skills=4;
    EffectsBinding effects{{&instruction,&instruction},reinterpret_cast<Render>(1),&decorative,&skills};
    Settings visual;
    {EffectsScope scope(effects,visual);assert(decorative==3&&skills==4);}
    visual.hideDecorativeEffects=true;
    {EffectsScope scope(effects,visual);assert(decorative==1&&skills==4);}
    assert(decorative==3&&skills==4);
    visual.hideSkillEffects=true;
    {EffectsScope scope(effects,visual);assert(decorative==1&&skills==1);}
    assert(decorative==3&&skills==4);
    visual.hideDecorativeEffects=false;
    {EffectsScope scope(effects,visual);assert(decorative==3&&skills==1);}
    assert(decorative==3&&skills==4);
    // The native SFX dispatch must skip only the selected owner category;
    // owner lookup failures and monster/player targets remain independent.
    effects.sfxCall=&instruction;effects.resolve=reinterpret_cast<Resolve>(&resolveOwner);effects.ctrlMap=&mapToken;
    for(auto &actor:actors)field<DWORD>(actor.data(),0x170)=5;
    field<int>(actors[0].data(),0x31c)=1;
    field<DWORD>(actors[1].data(),0x18c)=5;
    field<DWORD>(actors[2].data(),0x18c)=9;
    field<DWORD>(actors[3].data(),0x18c)=2;
    field<DWORD>(actors[4].data(),4)=1;
    alignas(4) std::array<unsigned char,0x600> effect{};
    std::array<void *,10> table{};table[9]=reinterpret_cast<void *>(&drawEffect);
    field<void **>(effect.data(),0)=table.data();field<DWORD>(effect.data(),0x170)=3;
    field<uint32_t>(effect.data(),0x5f8)=2;field<uint32_t>(effect.data(),0x5fc)=UINT32_MAX;
    Settings petSettings;
    assert(!hideSfx(effects,petSettings,effect.data())&&!resolves);
    petSettings.hidePetEffects=true;
    for(int skill:{0,1,-1}) { field<int>(effect.data(),0x5e8)=skill;assert(hideSfx(effects,petSettings,effect.data())); }
    field<uint32_t>(effect.data(),0x5f8)=3;assert(hideSfx(effects,petSettings,effect.data()));
    field<uint32_t>(effect.data(),0x5f8)=1;assert(!hideSfx(effects,petSettings,effect.data()));
    field<uint32_t>(effect.data(),0x5f8)=4;field<uint32_t>(effect.data(),0x5fc)=2;
    assert(!hideSfx(effects,petSettings,effect.data()));
    field<uint32_t>(effect.data(),0x5f8)=UINT32_MAX;assert(hideSfx(effects,petSettings,effect.data()));
    field<uint32_t>(effect.data(),0x5fc)=UINT32_MAX;assert(!hideSfx(effects,petSettings,effect.data()));
    field<uint32_t>(effect.data(),0x5f8)=5;assert(!hideSfx(effects,petSettings,effect.data()));
    petSettings.hidePetEffects=false;petSettings.hideDecorativeEffects=true;
    field<int>(effect.data(),0x5e8)=0;field<uint32_t>(effect.data(),0x5f8)=1;
    assert(hideSfx(effects,petSettings,effect.data()));
    field<int>(effect.data(),0x5e8)=1;assert(!hideSfx(effects,petSettings,effect.data()));
    petSettings.hideSkillEffects=true;assert(hideSfx(effects,petSettings,effect.data()));
    field<uint32_t>(effect.data(),0x5f8)=2;assert(!hideSfx(effects,petSettings,effect.data()));
    field<uint32_t>(effect.data(),0x5f8)=UINT32_MAX;field<uint32_t>(effect.data(),0x5fc)=1;
    assert(hideSfx(effects,petSettings,effect.data())); // Destination can identify a detached player effect.
    field<uint32_t>(effect.data(),0x5f8)=4;assert(!hideSfx(effects,petSettings,effect.data()));
    petSettings=Settings{};petSettings.hidePetEffects=true;
    field<uint32_t>(effect.data(),0x5f8)=2;
    const auto originalEffect=effect;
    const auto originalPet=actors[1];
    assert(!effectContext);
    { OwnerScope scope(effects,petSettings);
      sfxRenderHook(effect.data(),nullptr,&deviceToken);assert(!draws);
      { Settings show;OwnerScope nested(effects,show);sfxRenderHook(effect.data(),nullptr,&deviceToken);assert(draws==1); }
      sfxRenderHook(effect.data(),nullptr,&deviceToken);assert(draws==1);
    }
    assert(!effectContext);sfxRenderHook(effect.data(),nullptr,&deviceToken);assert(draws==2);
    assert(effect==originalEffect&&actors[1]==originalPet&&decorative==3&&skills==4);
    {
        Optimization renderer;
        Settings weather;
        weather.weatherFX=true;
        auto wind=effect;
        void *object=wind.data();
        constexpr uint64_t madrigal=(uint64_t(123)<<32)|1;
        field<uintptr_t>(object,0x16c)=123;
        auto place=[&](DWORD type,DWORD index,desert_wind::Source p){
            field<DWORD>(object,0x170)=type;
            field<DWORD>(object,0x174)=index;
            field<float>(object,0x160)=p.x+.48f;
            field<float>(object,0x164)=p.y-.45f;
            field<float>(object,0x168)=p.z;
        };
        auto rendered=[&]{
            const auto before=draws;
            sfxRenderHook(object,nullptr,&deviceToken);
            return draws==before+1;
        };
        OwnerScope scope(effects,weather);
        place(3,1942,desert_wind::bahara[0]);
        assert(rendered()); // No replacement during warmup.
        renderer.setWindWorld(madrigal);
        for(auto p:desert_wind::bahara){
            place(3,1942,p);
            assert(desert_wind::wind(p.x,p.z)==1 && !rendered());
            for(DWORD id:{417,436,1943,1944}){
                field<DWORD>(object,0x174)=id;
                assert(rendered());
            }
        }
        assert(desert_wind::wind(5908,8776)==1 && desert_wind::wind(3921,3146)==1);
        assert(desert_wind::wind(3500,3500)==0 && desert_wind::wind(7000,9200)==0);
        for(auto p:desert_wind::darkon){
            place(0,576,p);
            assert(desert_wind::wind(p.x,p.z)==1 && placedWind(object));
            field<float>(object,0x164)+=3;
            assert(!placedWind(object));
        }
        place(0,576,desert_wind::darkon[0]);
        auto &list=state().actors;
        const auto saved=list;
        void *items[]={effect.data(),object,actors[1].data()};
        int count=3;
        list.data=items;list.size=&count;list.compare=nullptr;
        list.sort=[](void *,size_t n,size_t,Compare){assert(n==2);};
        actorSortHook(items,3,sizeof(void *),nullptr);
        assert(count==2 && items[0]==effect.data() && items[1]==actors[1].data());
        list=saved;
        place(3,1942,desert_wind::bahara[0]);
        weather.weatherSand=false;
        assert(rendered() && !combined({{&renderer,weather}}).replaces(Settings::Weather::Sand));
        weather.weatherSand=true;
        assert(combined({{&renderer,weather}}).replaces(Settings::Weather::Sand));
        weather.weatherFX=false;
        assert(rendered());
        weather.weatherFX=true;
        field<uintptr_t>(object,0x16c)=124;
        assert(rendered());
        field<uintptr_t>(object,0x16c)=123;
        renderer.setWindWorld(madrigal+1);
        assert(rendered());
        renderer.setWindWorld(madrigal);
        assert(!rendered());
        renderer.setWindWorld(0);
        assert(rendered());
    }
    puts("PASS: Bahara and Darkon placements, native fallback, unrelated effects and actor list order.");
    // Native controls stay effective when the graphics master or engine boost changes.
    // Invalid call bytes prevent this fixture from installing a real game hook.
    auto &shared=state();
    const auto previousBinding=shared.binding;
    unsigned char untouchedCall[5]{};
    shared.binding=binding;shared.binding.call=untouchedCall;
    {
        Optimization owner;
        Settings requested;
        requested.limitShopSigns=requested.hideDecorativeEffects=requested.hideSkillEffects=requested.hidePetEffects=true;
        requested.shopSignDistance=35;requested.renderPlayers=requested.renderMonsters=requested.renderPets=false;
        requested.playerDrawPercent=50;requested.monsterDrawPercent=150;requested.petDrawPercent=75;
        for(bool enabled:{false,true})for(bool engine:{false,true}) {
            requested.enabled=enabled;
            owner.update(requested,engine);
            assert(shared.owners.size()==1);
            const auto &active=shared.owners.at(&owner);
            assert(active.limitShopSigns&&active.shopSignDistance==35);
            assert(active.hideDecorativeEffects&&active.hideSkillEffects&&active.hidePetEffects);
            assert(!active.renderPlayers&&!active.renderMonsters&&!active.renderPets);
            assert(active.playerDrawPercent==50&&active.monsterDrawPercent==150&&active.petDrawPercent==75);
            assert(!shared.installed);
        }
        owner.update(Settings{});
        assert(shared.owners.empty());
        assert(!memcmp(untouchedCall,"\0\0\0\0\0",5));
    }
    shared.binding=previousBinding;
    puts("PASS: native filter/visibility/range requests survive disabled graphics and engine changes.");
    puts("PASS: pet/system-pet ownership, player/monster isolation, missing-source fallback, skill independence, scoped virtual rendering and unchanged models/state.");
    puts("PASS: independent native decoration/skill switches, disabled no-op and exact option restoration.");
    puts("PASS: shop-sign range, own sign, stable order, invalid-position fallback, bounded list and exact restoration.");
}
