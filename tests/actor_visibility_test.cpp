#include "native_test_abi.hpp"
#include "optimization.cpp"
#include "render_pose_checks.hpp"
#include <cassert>
#include <cstdio>
void Log(const char *){}
namespace {
alignas(4) std::array<std::array<unsigned char,0x700>,7> actors{};
alignas(4) std::array<unsigned char,0x100> model{},property{};
int mapToken=0;size_t sortedCount=0,sortedStride=0;
void *sortedData=nullptr;
int __cdecl compare(const void *,const void *){return 0;}
void __cdecl sort(void *data,size_t count,size_t stride,optimization_detail::Compare cmp) {
    sortedData=data;sortedCount=count;sortedStride=stride;assert(cmp==&compare);
}
BOOL FENB_TEST_THISCALL resolve(void *map FENB_TEST_EDX,uint32_t id,void **out) {
    assert(map==&mapToken);if(id<1||id>7)return FALSE;*out=actors[id-1].data();return TRUE;
}
#if FENB_NATIVE_X86_ASM
unsigned compareBridge(void *object,unsigned index,float distance) {
    unsigned flags=0,a=0,c=0,d=0,b=0,i=0;void *actor=nullptr;
    std::array<float,8> xmm{};float *out=xmm.data();
    __asm {
        mov esi,object
        mov eax,index
        movss xmm0,distance
        movaps xmm1,xmm0
        movaps xmm2,xmm0
        movaps xmm3,xmm0
        movaps xmm4,xmm0
        movaps xmm5,xmm0
        movaps xmm6,xmm0
        movaps xmm7,xmm0
        mov ecx,0x1234
        mov edx,0x2345
        mov ebx,0x3456
        mov edi,0x4567
        call optimization_detail::actorDistanceThunk
        pushfd
        pop flags
        mov a,eax
        mov c,ecx
        mov d,edx
        mov b,ebx
        mov i,edi
        mov actor,esi
        mov eax,out
        movss [eax],xmm0
        movss [eax+4],xmm1
        movss [eax+8],xmm2
        movss [eax+12],xmm3
        movss [eax+16],xmm4
        movss [eax+20],xmm5
        movss [eax+24],xmm6
        movss [eax+28],xmm7
    }
    assert(a==index&&c==0x1234&&d==0x2345&&b==0x3456&&i==0x4567&&actor==object);
    for(float value:xmm)assert((std::isnan(value)&&std::isnan(distance))||value==distance);
    return flags&0x45; // CF, PF and ZF consumed by native comparisons.
}
#endif
}
int main() {
    pose_checks::run();
    using optimization_detail::field;
    assert(actor_visibility::displayPercent(0,100,400)==100);
    assert(actor_visibility::displayPercent(1000,100,400)==100);
    assert(actor_visibility::displayPercent(200,100,400)==50);
    assert(actor_visibility::displayPercent(0,200,550)==200);
    for(auto &actor:actors){field<DWORD>(actor.data(),0x170)=5;field<DWORD>(actor.data(),0x6e8)=1;}
    field<int>(actors[0].data(),0x31c)=field<int>(actors[1].data(),0x31c)=1;
    field<DWORD>(actors[2].data(),0x18c)=2;field<DWORD>(actors[2].data(),0x6e8)=2;
    field<DWORD>(actors[4].data(),0x18c)=5;field<DWORD>(actors[5].data(),0x18c)=9;
    field<DWORD>(actors[6].data(),0x170)=0;
    for(size_t i=0;i<7;++i)field<float>(actors[i].data(),0x2cc)=float(10*i);
    field<void *>(model.data(),0x90)=property.data();
    for(auto &actor:actors)field<void *>(actor.data(),0x178)=model.data();
    void *player=actors[0].data();void *objects[7]{};
    for(size_t i=0;i<7;++i)objects[i]=actors[i].data();
    // A shifted NPC predicate must never read the old field or hide a
    // peaceful NPC. An unvalidated field leaves non-pet NPCs untouched.
    {
        Settings filtered;filtered.renderMonsters=false;
        constexpr DWORD moved=0x6dc;
        field<DWORD>(actors[2].data(),moved)=1;
        assert(actor_visibility::visible(filtered,actors[2].data(),player,nullptr,-1,moved));
        assert(actor_visibility::visible(filtered,actors[2].data(),player,nullptr,-1,0));
        assert(!actor_visibility::visible(filtered,actors[3].data(),player,nullptr,-1,moved));
        field<DWORD>(actors[2].data(),moved)=0;
    }
    const auto before=actors;
    Settings s;assert(!actor_visibility::changed(s));
    s.playerDrawPercent=200;s.monsterDrawPercent=150;s.petDrawPercent=50;
    assert(actor_visibility::changed(s));
    for(float native:{50.f,125.f,200.f,425.f,450.f,550.f}) {
        assert(actor_visibility::cullDistance(s,actors[1].data(),player,native)==native*2);
        assert(actor_visibility::cullDistance(s,actors[2].data(),player,native)==native*1.5f);
        assert(actor_visibility::cullDistance(s,actors[4].data(),player,native)==native*.5f);
        for(unsigned id:{0u,3u,6u})assert(actor_visibility::cullDistance(s,actors[id].data(),player,native)==native);
    }
    s.playerDrawDistance=75;assert(actor_visibility::cullDistance(s,actors[1].data(),player,400)==75);
    const std::array<float,12> table={550,300,110,450,450,250,80,450,200,125,50,425};
    s.playerDrawDistance=0;
    for(int quality=0;quality<3;++quality)for(int category=0;category<4;++category) {
        property[0x81]=static_cast<unsigned char>(category*2);
        field<float>(actors[1].data(),0x2cc)=table[quality*4+category]*1.5f;
        s.playerDrawPercent=200;assert(actor_visibility::visible(s,actors[1].data(),player,table.data(),quality));
        s.playerDrawPercent=50;assert(!actor_visibility::visible(s,actors[1].data(),player,table.data(),quality));
    }
    property[0x81]=0;field<float>(actors[1].data(),0x2cc)=10;
    s=Settings{};
    assert(actor_visibility::compact(objects,7,s,player)==7);
    s.renderPlayers=false;assert(!actor_visibility::visible(s,actors[1].data(),player));
    assert(actor_visibility::visible(s,actors[2].data(),player));
    s.renderMonsters=s.renderPets=false;
    assert(actor_visibility::visible(s,player,player));
    assert(actor_visibility::visible(s,actors[3].data(),player)); // Peaceful NPC.
    assert(!actor_visibility::visible(s,actors[4].data(),player)&&!actor_visibility::visible(s,actors[5].data(),player));
    assert(actor_visibility::visible(s,actors[6].data(),player));
    const auto kept=actor_visibility::compact(objects,7,s,player);
    assert(kept==3&&objects[0]==player&&objects[1]==actors[3].data()&&objects[2]==actors[6].data());
    assert(actor_visibility::compact(objects,5001,s,player)==5001);
    assert(actor_visibility::visible(s,actors[1].data(),nullptr));
    s=Settings{};s.playerDrawDistance=10;s.monsterDrawDistance=19;s.petDrawDistance=45;
    assert(actor_visibility::visible(s,actors[1].data(),player)); // Inclusive limit.
    s.playerDrawDistance=9;assert(!actor_visibility::visible(s,actors[1].data(),player));
    assert(!actor_visibility::visible(s,actors[2].data(),player));
    assert(actor_visibility::visible(s,actors[4].data(),player)&&!actor_visibility::visible(s,actors[5].data(),player));
    field<float>(actors[1].data(),0x2cc)=std::numeric_limits<float>::quiet_NaN();
    assert(actor_visibility::visible(s,actors[1].data(),player));
    field<float>(actors[1].data(),0x2cc)=-1;assert(actor_visibility::visible(s,actors[1].data(),player));
    field<float>(actors[1].data(),0x2cc)=10;
    assert(actors==before);
    // The native sort receives the filtered count and retains its ABI. Other
    // sort calls and a missing render scope pass through unchanged.
    auto &state=optimization_detail::state();const auto saved=state.actors;
    int count=7;unsigned char instruction=0;void *active=player;
    for(size_t i=0;i<7;++i)objects[i]=actors[i].data();
    std::array<float,12> nativeRanges{};nativeRanges.fill(400);
    int quality=0;
    state.actors={&instruction,&sort,&compare,objects,&active,&count,nativeRanges.data(),&instruction,&quality};
    int flag=0;optimization_detail::EffectsBinding effects{{&instruction,&instruction},reinterpret_cast<optimization_detail::Render>(1),&flag,&flag,&instruction,reinterpret_cast<optimization_detail::Resolve>(&resolve),&mapToken};
#if FENB_NATIVE_X86_ASM
    s=Settings{};s.monsterDrawPercent=200;s.petDrawPercent=50;
    {
        optimization_detail::OwnerScope scope(effects,s,player,true);
        for(unsigned index=0;index<12;++index) {
            assert(compareBridge(actors[2].data(),index,600)==1); // Kept beyond native 400.
            assert(compareBridge(actors[2].data(),index,800)==0x40); // Inclusive 200% boundary.
            assert(compareBridge(actors[2].data(),index,801)==0);
            assert(compareBridge(actors[1].data(),index,600)==0); // Other group remains native.
            assert(compareBridge(actors[3].data(),index,600)==0); // Peaceful NPC remains native.
            assert(compareBridge(player,index,600)==0);
            assert(compareBridge(actors[4].data(),index,201)==0);
            assert(compareBridge(actors[4].data(),index,200)==0x40);
            assert(compareBridge(actors[2].data(),index,std::numeric_limits<float>::quiet_NaN())==0x45);
        }
    }
    assert(compareBridge(actors[2].data(),0,600)==0); // No scope uses native comparison.
    for(float range:nativeRanges)assert(range==400);
#endif
    s=Settings{};s.renderPlayers=s.renderMonsters=s.renderPets=false;
    {optimization_detail::OwnerScope scope(effects,s,player,true);optimization_detail::actorSortHook(objects,7,4,&compare);}
    assert(count==3&&sortedCount==3&&sortedStride==4&&sortedData==objects);
    optimization_detail::actorSortHook(objects,7,4,&compare);assert(sortedCount==7&&count==3);
    count=7;for(size_t i=0;i<7;++i)objects[i]=actors[i].data();
    void *other[7]{};
    {optimization_detail::OwnerScope scope(effects,s,player,true);optimization_detail::actorSortHook(other,7,4,&compare);}
    assert(sortedCount==7&&sortedData==other&&count==7);
    state.actors=saved;
    // Attached SFX and shop captions follow model visibility, while local
    // character captions, NPCs and unresolved owners remain visible.
    alignas(4) std::array<unsigned char,0x600> effect{};field<DWORD>(effect.data(),0x170)=3;
    field<uint32_t>(effect.data(),0x5fc)=UINT32_MAX;
    for(unsigned id:{2u,3u,5u,6u}){field<uint32_t>(effect.data(),0x5f8)=id;assert(optimization_detail::hideSfx(effects,s,effect.data(),player,true));}
    for(unsigned id:{1u,4u,99u}){field<uint32_t>(effect.data(),0x5f8)=id;assert(!optimization_detail::hideSfx(effects,s,effect.data(),player,true));}
    field<uint32_t>(effect.data(),0x5f8)=5;assert(!optimization_detail::hideSfx(effects,s,effect.data(),player,false));
    alignas(4) std::array<unsigned char,0x7c> captions[3]{};
    void *entries[3]{};for(int i=0;i<3;++i){entries[i]=captions[i].data();field<void *>(entries[i],0x78)=actors[i].data();}
    void **data=entries;count=3;
    optimization_detail::Binding shops{&instruction,reinterpret_cast<optimization_detail::Render>(1),&data,&count,&active};
    {optimization_detail::Filter filter(shops,s,true);assert(count==1&&data[0]==entries[0]);}
    assert(count==3&&data==entries&&actors==before);
    // Percentage limits also govern attached effects and shop captions, using
    // the same native model category/quality as the earlier culling decision.
    s=Settings{};s.playerDrawPercent=50;s.monsterDrawPercent=200;
    field<float>(actors[1].data(),0x2cc)=250;field<float>(actors[2].data(),0x2cc)=600;
    field<uint32_t>(effect.data(),0x5f8)=2;
    assert(optimization_detail::hideSfx(effects,s,effect.data(),player,true,nativeRanges.data(),quality));
    field<uint32_t>(effect.data(),0x5f8)=3;
    assert(!optimization_detail::hideSfx(effects,s,effect.data(),player,true,nativeRanges.data(),quality));
    {optimization_detail::Filter filter(shops,s,true,nativeRanges.data(),quality);assert(count==2&&data[0]==entries[0]&&data[1]==entries[2]);}
    field<float>(actors[1].data(),0x2cc)=10;field<float>(actors[2].data(),0x2cc)=20;
    assert(count==3&&data==entries&&actors==before);
    std::map<const Optimization *,Settings> owners;
    Settings a,b;a.playerDrawDistance=100;b.playerDrawDistance=40;b.renderPets=false;
    a.playerDrawPercent=200;b.playerDrawPercent=150;b.monsterDrawPercent=50;
    owners[reinterpret_cast<const Optimization *>(1)]=a;owners[reinterpret_cast<const Optimization *>(2)]=b;
    auto merged=optimization_detail::combined(owners);assert(merged.playerDrawDistance==40&&!merged.renderPets&&merged.renderPlayers);
    assert(merged.playerDrawPercent==150&&merged.monsterDrawPercent==50&&merged.petDrawPercent==100);
    owners.erase(reinterpret_cast<const Optimization *>(2));merged=optimization_detail::combined(owners);assert(merged.playerDrawDistance==100&&merged.renderPets);
    assert(merged.playerDrawPercent==200&&merged.monsterDrawPercent==100);
    for(DWORD peaceful:{0x6e8u,0x6f0u}) {
        const DWORD layout=peaceful;
        actors=before;
        if(peaceful!=0x6e8) {
            // Contradict the old field to catch a fallback to the legacy layout.
            field<DWORD>(actors[2].data(),0x6e8)=1;
            field<DWORD>(actors[3].data(),0x6e8)=2;
        }
        field<DWORD>(actors[2].data(),peaceful)=2;
        field<DWORD>(actors[3].data(),peaceful)=1;
        const auto untouched=actors;
        assert(actor_visibility::kind(actors[2].data(),layout)==actor_visibility::Kind::Monster);
        assert(actor_visibility::kind(actors[3].data(),layout)==actor_visibility::Kind::Other);
        s=Settings{};s.renderMonsters=false;s.monsterDrawPercent=50;
        assert(actor_visibility::cullDistance(s,actors[2].data(),player,400,layout)==200);
        assert(actor_visibility::cullDistance(s,actors[3].data(),player,400,layout)==400);
        for(unsigned id:{3u,4u}) {
            field<uint32_t>(effect.data(),0x5f8)=id;
            assert(optimization_detail::hideSfx(effects,s,effect.data(),player,true,nullptr,-1,layout)==(id==3));
        }
        field<void *>(captions[1].data(),0x78)=actors[3].data();
        {optimization_detail::Filter filter(shops,s,true,nullptr,-1,layout);
            assert(count==2&&data[0]==entries[0]&&data[1]==entries[1]);}
        for(size_t i=0;i<7;++i)objects[i]=actors[i].data();count=7;
        state.actors={&instruction,&sort,&compare,objects,&active,&count,nativeRanges.data(),&instruction,&quality,layout};
        {optimization_detail::OwnerScope scope(effects,s,player,true,nullptr,-1,layout);
            optimization_detail::actorSortHook(objects,7,4,&compare);}
        assert(count==6&&sortedCount==6&&objects[2]==actors[3].data());
#if FENB_NATIVE_X86_ASM
        {optimization_detail::OwnerScope scope(effects,s,player,true,nullptr,-1,layout);
            assert(compareBridge(actors[2].data(),0,201)==0);
            assert(compareBridge(actors[3].data(),0,201)==1);}
#endif
        assert(actors==untouched);
        state.actors=saved;count=3;
    }
    actors=before;
    puts("PASS: legacy/expanded NPC isolation reaches model lists, distance comparison, attached SFX and shop captions.");
    puts("PASS: independent actor switches/ranges, camera-distance boundaries, self/NPC isolation, invalid-distance fallback, bounded stable render list, sort ABI, captions/SFX and multi-owner requests; actor data unchanged.");
}
