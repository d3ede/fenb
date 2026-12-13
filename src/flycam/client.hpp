#pragma once
#include "runtime.hpp"
#include "presentation_binding.hpp"
#include "native_sfx_follow.hpp"
#include "native_window_layout.hpp"

namespace flycam {
using Transform=void(__thiscall *)(void *,void *,void *);
using Render=void(__thiscall *)(void *,void *);
template<class T> T &at(void *p,size_t offset) {
    return *reinterpret_cast<T *>(static_cast<BYTE *>(p)+offset);
}
struct Client {
    void **cameraTable=nullptr,**player=nullptr,**camera=nullptr,**panel=nullptr;
    unsigned char *keys=nullptr;
    float *vectors=nullptr;
    native_window_layout::Layout layout{};
    std::unordered_map<void **,Render> actors;
    native_patch::Set changes;
    Transform transform=nullptr;
    Runtime *owner=nullptr;
    void *self=nullptr,*scene=nullptr;
    DWORD thread=0;
    bool discover(HMODULE module) {
        client_detail::Image image(module);
        auto c=presentation_detail::camera(image);
        auto m=presentation_detail::mover(image);
        auto &binding=native_binding::cached;
        if(!c||!m||m.player!=c.player||!binding.discover(module,image)||
           !native_window_layout::discover(module,layout))return false;
        auto *base=reinterpret_cast<BYTE *>(module);
        if(binding.address(0x7b8cf4)!=base+c.table||binding.address(0x842168)!=base+c.player||
           !image.section(binding.rva(0x841d10),256,IMAGE_SCN_MEM_WRITE))return false;
        cameraTable=reinterpret_cast<void **>(base+c.table);
        player=reinterpret_cast<void **>(base+c.player);
        camera=reinterpret_cast<void **>(binding.address(0x847aa8));
        panel=reinterpret_cast<void **>(binding.address(0x91d760));
        keys=binding.address(0x841d10);
        vectors=reinterpret_cast<float *>(base+c.vectors);
        auto add=[&](void **table) {
            if(!table||!image.section(image.relative(DWORD(table[9])),1,IMAGE_SCN_MEM_EXECUTE))return false;
            actors[table]=reinterpret_cast<Render>(table[9]);
            return true;
        };
        if(!add(reinterpret_cast<void **>(base+m.table)))return false;
        for(auto &entry:native_sfx_follow::records) {
            auto **table=reinterpret_cast<void **>(binding.address(entry.vtable));
            if(!table||table[6]!=binding.address(entry.process)||!add(table))return false;
        }
        return camera&&panel&&keys;
    }
    bool live() const {
        return owner&&GetCurrentThreadId()==thread&&*player==self&&at<void *>(self,0x16c)==scene;
    }
    void neutral() const {
        if(!live())return;
        std::fill_n(keys,256,0);
        if(auto *p=*panel) {
            at<BYTE>(p,0x45)=0;
            at<DWORD>(p,layout.autoAttack)=0;
            at<DWORD>(p,layout.command)=UINT32_MAX;
        }
    }
    bool attach(Runtime *);
    void detach() {
        changes.clear();
        owner=nullptr;self=scene=nullptr;
    }
};
inline Client game;
inline bool supported=false;

inline void __fastcall view(void *p,void *,void *d,void *world) {
    auto &g=game;
    if(!g.live()||p!=*g.camera)return g.transform(p,d,world);
    auto &f=g.owner->flight;
    auto &eye=at<Vec>(p,4),&look=at<Vec>(p,0x90);
    auto &quake=at<int>(p,0xe0);
    const auto oldEye=eye,oldLook=look;
    const int oldQuake=quake;
    float old[9];std::copy_n(g.vectors,9,old);
    eye=f.eye;look=eye+f.forward();quake=0;
    const Vec values[]={eye,look,f.forward()};
    std::memcpy(g.vectors,values,sizeof(values));
    g.transform(p,d,world);
    // Some views reuse the projection instead of setting it each frame.
    if(f.fov||g.owner->changedProjection) {
        D3DMATRIX m{},out{};
        if(SUCCEEDED(g.owner->device->GetTransform(D3DTS_PROJECTION,&m))) {
            const auto *selected=g.owner->transform(D3DTS_PROJECTION,&m,out);
            if(selected!=&m)g.owner->device->SetTransform(D3DTS_PROJECTION,selected);
        }
    }
    eye=oldEye;look=oldLook;quake=oldQuake;
    std::copy_n(old,9,g.vectors);
}
inline bool hidden(void *object,void *self) {
    if(object==self)return true;
    if(at<DWORD>(object,0x170)!=3)return false;
    const auto id=at<DWORD>(self,0x2d4);
    return id && id!=UINT32_MAX && (at<DWORD>(object,0x5f8)==id||at<DWORD>(object,0x5fc)==id);
}
inline void __fastcall render(void *p,void *,void *device) {
    if(game.live()&&game.owner->flight.invisible&&hidden(p,game.self))return;
    const auto it=game.actors.find(at<void **>(p,0));
    if(it!=game.actors.end())it->second(p,device);
}
inline bool Client::attach(Runtime *r) {
    if(owner||!supported||!*player||!*panel||!*camera||at<void **>(*camera,0)!=cameraTable)return false;
    auto *world=at<void *>(*player,0x16c);
    if(!world||!r->flight.start(at<Vec>(*camera,4),at<Vec>(*camera,0x90)))return false;
    // Chain the current camera callback, including a running FPS adapter.
    transform=reinterpret_cast<Transform>(cameraTable[1]);
    if(!transform||!changes.pointer(cameraTable+1,cameraTable[1],reinterpret_cast<void *>(&view)))return false;
    for(auto [table,original]:actors)
        if(!changes.pointer(table+9,reinterpret_cast<void *>(original),reinterpret_cast<void *>(&render)))return false;
    if(!changes.apply())return false;
    self=*player;scene=world;thread=GetCurrentThreadId();owner=r;
    neutral();
    return true;
}
}
