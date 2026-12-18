#pragma once
#include "settings.hpp"

// Called only for the guarded native render-list layout, never world updates.
namespace actor_visibility {
// Legacy positive world-unit limits remain effective until the user edits them.
inline float displayPercent(float legacy,float percent,float nativeMaximum) {
    return legacy>0&&legacy<nativeMaximum&&std::isfinite(legacy)?std::clamp(100.f*legacy/nativeMaximum,1.f,100.f):percent;
}
template<class T> const T &field(const void *object,size_t offset) {
    return *reinterpret_cast<const T *>(static_cast<const unsigned char *>(object)+offset);
}
enum class Kind { Other,Player,Monster,Pet };
inline bool changed(const Settings &s) {
    return !s.renderPlayers || !s.renderMonsters || !s.renderPets ||
        s.playerDrawDistance>0 || s.monsterDrawDistance>0 || s.petDrawDistance>0 ||
        s.playerDrawPercent!=100 || s.monsterDrawPercent!=100 || s.petDrawPercent!=100;
}
inline constexpr DWORD legacyPeaceful=0x6e8;
inline Kind kind(const void *object,DWORD peaceful=legacyPeaceful) {
    if(!object || field<DWORD>(object,0x170)!=5)return Kind::Other;
    if(field<int>(object,0x31c))return Kind::Player;
    const auto ai=field<DWORD>(object,0x18c);
    if(ai==5 || ai==9)return Kind::Pet;
    // Same field/value as the native IsPeaceful predicate. This includes
    // passive combat mobs and bosses while retaining peaceful town NPCs.
    return !peaceful || field<DWORD>(object,peaceful)==1 ? Kind::Other : Kind::Monster;
}
inline float cullDistance(const Settings &s,const void *object,const void *player,float native,DWORD peaceful=legacyPeaceful) {
    if(!object || !player || object==player)return native;
    float percent=100,legacy=0;
    switch(kind(object,peaceful)) {
    case Kind::Player:percent=s.playerDrawPercent;legacy=s.playerDrawDistance;break;
    case Kind::Monster:percent=s.monsterDrawPercent;legacy=s.monsterDrawDistance;break;
    case Kind::Pet:percent=s.petDrawPercent;legacy=s.petDrawDistance;break;
    case Kind::Other:return native;
    }
    percent=std::isfinite(percent)?std::clamp(percent,1.f,200.f):100.f;
    const float scaled=percent==100?native:native*(percent/100.f);
    return legacy>0&&std::isfinite(legacy)?std::min(scaled,legacy):scaled;
}
inline bool visible(const Settings &s,const void *object,const void *player,const float *ranges=nullptr,int quality=-1,DWORD peaceful=legacyPeaceful) {
    if(!object || !player || object==player)return true;
    bool enabled=true;float limit=0,percent=100;
    switch(kind(object,peaceful)) {
    case Kind::Player:enabled=s.renderPlayers;limit=s.playerDrawDistance;percent=s.playerDrawPercent;break;
    case Kind::Monster:enabled=s.renderMonsters;limit=s.monsterDrawDistance;percent=s.monsterDrawPercent;break;
    case Kind::Pet:enabled=s.renderPets;limit=s.petDrawDistance;percent=s.petDrawPercent;break;
    case Kind::Other:return true;
    }
    if(!enabled)return false;
    if(percent!=100 && ranges && quality>=0 && quality<3) {
        // Same model-property category and quality row as the native COMISS.
        // Missing models retain the legacy/fail-open behavior.
        const auto *model=field<const void *>(object,0x178);
        const auto *property=model?field<const void *>(model,0x90):nullptr;
        if(property)limit=cullDistance(s,object,player,ranges[quality*4+((field<unsigned char>(property,0x81)>>1)&3)],peaceful);
    }
    // Native camera distance is computed before the guarded sort call.
    // Missing limits and invalid distances fail open.
    const float distance=field<float>(object,0x2cc);
    return !(limit>0) || !std::isfinite(distance) || distance<0 || distance<=limit;
}
inline size_t compact(void **objects,size_t count,const Settings &s,const void *player,const float *ranges=nullptr,int quality=-1,DWORD peaceful=legacyPeaceful) {
    if(!objects || count>5000 || !player || !changed(s))return count;
    size_t kept=0;
    for(size_t i=0;i<count;++i)if(visible(s,objects[i],player,ranges,quality,peaceful))objects[kept++]=objects[i];
    return kept;
}
}
