#include "native_animation.hpp"
#include "native_mover.hpp"
#include "native_mover_legacy.hpp"
#include "native_mover_services.hpp"
#include "native_world.hpp"
#include "native_camera.hpp"
#include "native_app.hpp"
#include "native_hybrid.hpp"
#include "visual_camera.hpp"
#include "fps_limiter.hpp"
#include "environment.hpp"
#if __has_include("native_sfx_follow.hpp")
#include "native_sfx_follow.hpp"
#define FENB_BINDING_SFX 1
#endif
#include <cstdio>
#include <vector>
#include <bit>

void Log(const char *message) { std::printf("%s\n",message); }
namespace {
struct Region { unsigned char *address;DWORD protection;std::vector<unsigned char> bytes; };
std::vector<Region> snapshot(HMODULE image) {
    auto *base=reinterpret_cast<unsigned char *>(image);
    auto *dos=reinterpret_cast<IMAGE_DOS_HEADER *>(base);
    auto *nt=reinterpret_cast<IMAGE_NT_HEADERS32 *>(base+dos->e_lfanew);
    std::vector<Region> result;
    auto *cursor=base,*end=base+nt->OptionalHeader.SizeOfImage;
    while(cursor<end) {
        MEMORY_BASIC_INFORMATION info{};
        if(!VirtualQuery(cursor,&info,sizeof(info))) return {};
        auto *next=std::min(static_cast<unsigned char *>(info.BaseAddress)+info.RegionSize,end);
        if(next<=cursor) return {};
        if(info.AllocationBase==image && info.State==MEM_COMMIT && !(info.Protect&(PAGE_NOACCESS|PAGE_GUARD))) {
            Region region{cursor,info.Protect,{}};region.bytes.resize(size_t(next-cursor));SIZE_T count=0;
            if(!ReadProcessMemory(GetCurrentProcess(),cursor,region.bytes.data(),region.bytes.size(),&count) || count!=region.bytes.size()) return {};
            result.push_back(std::move(region));
        }
        cursor=next;
    }
    return result;
}
bool identical(const std::vector<Region> &before) {
    bool ok=true;
    for(auto &region:before) {
        std::vector<unsigned char> bytes(region.bytes.size());SIZE_T count=0;
        if(!ReadProcessMemory(GetCurrentProcess(),region.address,bytes.data(),bytes.size(),&count) || count!=bytes.size() || bytes!=region.bytes) {
            size_t offset=0;while(offset<bytes.size() && bytes[offset]==region.bytes[offset]) ++offset;
            std::fprintf(stderr,"Mapped PE changed after uninstall at %p +0x%zx\n",region.address,offset);ok=false;
        }
        // VirtualProtect may split a region around a patch. Every subregion must
        // have its original protection after the reverse transaction finishes.
        auto *cursor=region.address,*end=cursor+region.bytes.size();
        while(cursor<end) {
            MEMORY_BASIC_INFORMATION info{};
            if(!VirtualQuery(cursor,&info,sizeof(info)) || info.Protect!=region.protection) {
                std::fprintf(stderr,"Mapped PE page protection changed at %p: expected 0x%lx, actual 0x%lx\n",cursor,region.protection,info.Protect);ok=false;break;
            }
            auto *next=std::min(static_cast<unsigned char *>(info.BaseAddress)+info.RegionSize,end);
            if(next<=cursor) { ok=false;break; }cursor=next;
        }
    }
    return ok;
}
struct Adapter { const char *name;bool (*install)();void (*uninstall)(); };
bool backgroundEntrypointsInstalled() {
    const auto callsHook=[](DWORD reference,void *hook,bool imported=false) {
        const auto *site=native_binding::cached.address(reference);
        if(!site || site[0]!=0xe8 || (imported && site[5]!=0x90))return false;
        int32_t displacement=0;std::memcpy(&displacement,site+1,4);
        return uintptr_t(site)+5+displacement==reinterpret_cast<uintptr_t>(hook);
    };
    // WinMain has an inlined copy of Run. Both copies must reach the same
    // opt-in lifecycle; testing only the unused member loop missed the live cap.
    const bool connected=
        callsHook(0xe2f61,reinterpret_cast<void *>(&native_background::getMessageHook),true) &&
        callsHook(0xebab3,reinterpret_cast<void *>(&native_background::getMessageHook),true) &&
        callsHook(0xe2fb1,reinterpret_cast<void *>(&native_background::sleepHook),true) &&
        callsHook(0xebb04,reinterpret_cast<void *>(&native_background::sleepHook),true) &&
        callsHook(0xe2fc5,reinterpret_cast<void *>(&native_background::environmentHook)) &&
        callsHook(0xebb15,reinterpret_cast<void *>(&native_background::environmentHook)) &&
        callsHook(0xec186,reinterpret_cast<void *>(&native_background::canRenderHook));
    std::printf("Background WinMain and framework entrypoints connected: %d\n",connected);
    return connected;
}
bool materializeWritablePages(HMODULE image) {
    auto *base=reinterpret_cast<unsigned char *>(image);
    auto *dos=reinterpret_cast<IMAGE_DOS_HEADER *>(base);
    auto *nt=reinterpret_cast<IMAGE_NT_HEADERS32 *>(base+dos->e_lfanew);
    auto *sections=IMAGE_FIRST_SECTION(nt);
    for(unsigned i=0;i<nt->FileHeader.NumberOfSections;++i) {
        const auto &s=sections[i];if(!(s.Characteristics&IMAGE_SCN_MEM_WRITE))continue;
        for(DWORD offset=0;offset<s.Misc.VirtualSize;offset+=4096) {
            auto *byte=reinterpret_cast<volatile unsigned char *>(base+s.VirtualAddress+offset);
            MEMORY_BASIC_INFORMATION info{};
            if(!VirtualQuery(const_cast<unsigned char *>(byte),&info,sizeof(info)) ||
               !(info.Protect&(PAGE_READWRITE|PAGE_WRITECOPY|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)))return false;
            const unsigned char same=*byte;*byte=same;
        }
    }
    return true;
}
bool checkMutation(HMODULE image,DWORD at,const char *name,bool shouldInstall=false) {
    auto *byte=reinterpret_cast<unsigned char *>(image)+at;
    DWORD protection=0,ignored=0;
    if(!VirtualProtect(byte,1,PAGE_EXECUTE_READWRITE,&protection))return false;
    const auto original=*byte;*byte^=0x08;
    if(!VirtualProtect(byte,1,protection,&ignored))return false;
    const auto corrupted=snapshot(image);
    if(shouldInstall)native_binding::cached={}; // Force discovery with different alignment bytes.
    const bool accepted=native_hybrid::install();native_hybrid::uninstall();
    const bool untouched=identical(corrupted);
    if(!VirtualProtect(byte,1,PAGE_EXECUTE_READWRITE,&ignored))return false;
    *byte=original;
    if(!VirtualProtect(byte,1,protection,&ignored))return false;
    const bool recovered=native_binding::prepare(image);
    std::printf("ABI mutation %s: rejected=%d untouched=%d recovered=%d\n",name,!accepted,untouched,recovered);
    return accepted==shouldInstall && untouched && recovered;
}
bool rejectionAndMutableData(HMODULE image) {
    if(!native_binding::prepare(image))return false;
    const auto code=native_binding::cached.rva(0x368500);
    const auto call=native_binding::cached.rva(0x309ad8)+1;
    const auto repeatCall=native_binding::cached.rva(0x140982)+1;
    const auto completion=native_binding::cached.rva(0x35d8f0)+7;
    const auto effectCall=native_binding::cached.rva(0x35ec9d)+1;
    const auto ownedEffectCall=native_binding::cached.rva(0x33763f)+1;
    const auto cloudStore=native_binding::cached.rva(0x3897ef)+4;
    const auto terrainCloudStore=native_binding::cached.rva(0x2f8d94)+4;
    const auto selectedMember=native_binding::cached.rva(0x1409f3)+7;
    const auto rollMember=native_binding::cached.rva(0x151a08)-6;
    const auto targetCheckCall=native_binding::cached.rva(0x140972)+1;
    const auto messageImport=native_binding::cached.rva(0xebab3)+2;
    const auto renderPermission=native_binding::cached.rva(0xec186)+1;
    const auto entryMessage=native_binding::cached.rva(0xe2f61)+2;
    const auto entrySleep=native_binding::cached.rva(0xe2fb1)+2;
    const auto entryEnvironment=native_binding::cached.rva(0xe2fc5)+1;
    const auto moverAction=native_binding::cached.rva(0x140892)+12;
    const auto worldDevice=native_binding::cached.rva(0x38fe70)+68;
    const auto descriptor=native_binding::cached.rva(0x83760c)+8;
    // A wrong callee must fail even when the CALL opcode and register ABI match.
    if(!checkMutation(image,native_binding::cached.rva(0x151330)-1,"function padding",true) ||
       !checkMutation(image,call,"action CALL target") || !checkMutation(image,code,"animation instruction") ||
       !checkMutation(image,moverAction,"mover action member") ||
       !checkMutation(image,worldDevice,"world device member") ||
       !checkMutation(image,descriptor,"SFX RTTI identity") ||
       !checkMutation(image,repeatCall,"auto-attack request CALL target") ||
       !checkMutation(image,completion,"animation completion instruction") ||
       !checkMutation(image,effectCall,"render-driven SFX CALL target") ||
       !checkMutation(image,ownedEffectCall,"RTTI-owned SFX CALL target") ||
       !checkMutation(image,cloudStore,"cloud-layer offset store") ||
       !checkMutation(image,terrainCloudStore,"terrain cloud-layer offset store") ||
       !checkMutation(image,selectedMember,"window selected-command member") ||
       !checkMutation(image,rollMember,"window flight-roll member") ||
       !checkMutation(image,targetCheckCall,"native target-permission callee") ||
       !checkMutation(image,messageImport,"inactive GetMessage import") ||
       !checkMutation(image,renderPermission,"background render-permission CALL target") ||
       !checkMutation(image,entryMessage,"WinMain inactive GetMessage import") ||
       !checkMutation(image,entrySleep,"WinMain lost-device Sleep import") ||
       !checkMutation(image,entryEnvironment,"WinMain environment CALL target"))return false;
    // A live player's pointer is mutable gameplay state, not an ABI signature.
    auto **slot=reinterpret_cast<void **>(native_binding::cached.address(0x842168));
    DWORD protection=0,ignored=0;
    // Writing a mapped PE can promote WRITECOPY to READWRITE. Restore the
    // fixture's protection as well as its value before the byte/page audit.
    if(!VirtualProtect(slot,sizeof(void *),PAGE_READWRITE,&protection))return false;
    void *original=*slot;*slot=reinterpret_cast<unsigned char *>(image)+code;
    const bool mutableAccepted=native_binding::prepare(image);*slot=original;
    if(!VirtualProtect(slot,sizeof(void *),protection,&ignored))return false;
    const bool restored=native_binding::prepare(image);
    std::printf("Mutable player slot: accepted=%d restored=%d\n",mutableAccepted,restored);
    return mutableAccepted && restored;
}
bool presentationRoundTrip(HMODULE image) {
    client_detail::Image initial(image);
    const auto cameraBinding=presentation_detail::camera(initial);
    const auto moverBinding=presentation_detail::mover(initial);
    if(!cameraBinding || !moverBinding || cameraBinding.player!=moverBinding.player)return false;
    auto **moverTable=reinterpret_cast<void **>(reinterpret_cast<unsigned char *>(image)+moverBinding.table);
    std::array<void *,10> nativeMover{};std::copy_n(moverTable,10,nativeMover.begin());
    for(int cycle=0;cycle<2;++cycle) {
        visual_animation::install(image);
        const bool animation=visual_animation::enabled;
        const bool camera=visual_camera::install(image);
        const bool moverUnchanged=std::equal(nativeMover.begin(),nativeMover.end(),moverTable);
        std::printf("Presentation cycle %d: animation=%d camera=%d nativeMoverUnchanged=%d\n",cycle+1,animation,camera,moverUnchanged);
        visual_camera::uninstall();visual_animation::uninstall();
        if(!animation || !camera || !moverUnchanged)return false;
    }
    // An ABI mismatch must still reject the image without installing a subset.
    client_detail::Image scan(image);const auto binding=presentation_detail::animation(scan);
    if(!binding)return false;
    auto *table=reinterpret_cast<void **>(reinterpret_cast<unsigned char *>(image)+binding.table);
    auto *entry=static_cast<unsigned char *>(table[0]);
    DWORD protection=0,ignored=0;
    if(!VirtualProtect(entry,1,PAGE_EXECUTE_READWRITE,&protection))return false;
    const auto original=*entry;*entry=0xcc;
    visual_animation::install(image);const bool rejected=!visual_animation::enabled;
    visual_animation::uninstall();*entry=original;
    if(!VirtualProtect(entry,1,protection,&ignored))return false;
    return rejected;
}
bool fpsAndBackgroundRoundTrip(HMODULE image) {
    // The entrypoint-free mapping has never constructed its application. Set
    // only the local singleton's vtable, as its constructor would, for discovery.
    client_detail::Image scan(image);
    const auto app=scan.relative(scan.value(native_binding::cached.rva(0xe2fc0)+1));
    const auto type=scan.string(".?AVCNeuzApp@@");
    const auto table=type>=8?scan.typeTable(type-8):0;
    if(!app || !table)return false;
    auto **singleton=reinterpret_cast<void **>(reinterpret_cast<unsigned char *>(image)+app);
    auto *previous=*singleton;
    *singleton=reinterpret_cast<unsigned char *>(image)+table;
    auto binding=fps_detail::InspectImage(image);
    if(!binding){*singleton=previous;return false;}
    const auto environment=environment_detail::InspectImage(image);
    if(!environment || environment.worldId!=native_binding::cached.layout.worldId){*singleton=previous;std::fprintf(stderr,"Native environment ABI rejected\n");return false;}
    std::puts("Native environment: clock, sky, weather, player and render binding accepted.");
    const auto tick=*binding.lastTick;
    const auto elapsed=*binding.elapsed;
    const auto flag=*binding.enabled;
    bool ok=true;
    // Exercise the production owner/order path, including cold ABI discovery
    // after FrameMove is replaced. Never invoke a mapped game callback.
    for(bool backgroundFirst:{false,true}) {
        native_binding::cached={};
        fps_detail::State state(binding);
        FpsLimiter limiter(state);
        if(backgroundFirst) {
            limiter.update(false,true);
            ok=ok && native_background::installed && !state.nativeHybrid &&
                *binding.enabled==flag && backgroundEntrypointsInstalled();
        }
        limiter.update(true,true);
        const bool combined=limiter.active() && state.nativeHybrid && native_hybrid::installed &&
            native_background::installed && state.owners==1 && state.backgroundOwners==1 &&
            *binding.enabled==0 && *binding.frameMove!=binding.originalMove && backgroundEntrypointsInstalled();
        limiter.update(true,false);
        const bool unlockOnly=state.nativeHybrid && !native_background::installed &&
            state.owners==1 && !state.backgroundOwners && *binding.enabled==0;
        limiter.update(false,true);
        const bool backgroundOnly=!state.nativeHybrid && native_background::installed &&
            !state.owners && state.backgroundOwners==1 && *binding.enabled==flag && backgroundEntrypointsInstalled();
        limiter.update(false,false);
        const bool restored=!native_hybrid::installed && !native_background::installed &&
            !state.owners && !state.backgroundOwners && *binding.frameMove==binding.originalMove && *binding.enabled==flag;
        std::printf("FPS/background production lifecycle (background first=%d): combined=%d unlock-only=%d background-only=%d restored=%d\n",
            backgroundFirst,combined,unlockOnly,backgroundOnly,restored);
        ok=ok && combined && unlockOnly && backgroundOnly && restored;
    }
    // Disabling the real limiter resets these mutable clock fields; restore
    // the disposable fixture's initial values for the full-image byte audit.
    *binding.lastTick=tick;*binding.elapsed=elapsed;
    *singleton=previous;
    return ok;
}
int64_t fallbackNow=0;
unsigned fallbackMoves=0;
bool fallbackBadDelta=false;
int64_t fallbackCounter() { return fallbackNow; }
HRESULT __fastcall fallbackMove(void *application,void *) {
    ++fallbackMoves;
    fallbackBadDelta|=std::abs(*reinterpret_cast<float *>(static_cast<unsigned char *>(application)+0xf4)-.016f)>1e-7;
    return S_OK;
}
bool cloudFallbackRoundTrip(HMODULE image) {
    // The updated actor ABI must stay rejected. Cloud probes can still resolve
    // independently, without trusting any changed CMover field offsets.
    native_binding::cached={};
    if(native_binding::prepare(image))return false;
    native_layer_time::Binding layers;
    if(!layers.discover(image))return false;
    client_detail::Image scan(image);
    const auto &appProbe=*std::lower_bound(std::begin(native_binding::catalog::specs),std::end(native_binding::catalog::specs),0xe2fc0u,
        [](const auto &s,DWORD ref) { return s.reference<ref; });
    const auto appAnchor=scan.find(appProbe.probe);
    const auto app=appAnchor?scan.relative(scan.value(appAnchor+appProbe.offset+1)):0;
    const auto type=scan.string(".?AVCNeuzApp@@");
    const auto table=type>=8?scan.typeTable(type-8):0;
    if(!app || !table)return false;
    auto **singleton=reinterpret_cast<void **>(reinterpret_cast<unsigned char *>(image)+app);
    auto *previous=*singleton;*singleton=reinterpret_cast<unsigned char *>(image)+table;
    auto binding=fps_detail::InspectImage(image);
    if(!binding){*singleton=previous;return false;}
    const auto nativeMove=*binding.frameMove;
    auto replace=[&](fps_detail::FrameMove move) {
        DWORD protection=0,ignored=0;
        if(!VirtualProtect(binding.frameMove,4,PAGE_READWRITE,&protection))return false;
        *binding.frameMove=move;
        return VirtualProtect(binding.frameMove,4,protection,&ignored)!=FALSE;
    };
    binding.originalMove=std::bit_cast<fps_detail::FrameMove>(&fallbackMove);
    if(!replace(binding.originalMove)){*singleton=previous;return false;}
    auto &active=*reinterpret_cast<unsigned char *>(static_cast<char *>(binding.application)+0xa8);
    const auto previousActive=active;
    const auto previousTick=*binding.lastTick;
    const auto previousElapsed=*binding.elapsed;
    const auto previousRenderElapsed=*binding.frameElapsed;
    active=1;
    float phases[6]{};
    for(size_t i=0;i<6;++i)phases[i]=*reinterpret_cast<float *>(layers.address(native_layer_time::References[8+i]));
    fps_detail::State state(binding);state.frequency=1000000;state.counter=&fallbackCounter;
    bool ok=true;
    {
        FpsLimiter first(state),second(state);first.update(true);second.update(true);
        ok=first.active() && !state.nativeHybrid && native_layer_time::installed && native_sfx_time::renderOnly && state.owners==2;
        for(int fps:{30,60,144,240,500,1000}) {
            state.scheduler.reset();native_layer_time::reset();fallbackMoves=0;fallbackBadDelta=false;
            if(!native_layer_time::installed){ok=false;break;}
            for(size_t i=0;i<6;++i)*native_layer_time::offsets[i]=i%2?-.5f:.25f;
            for(int frame=0;frame<=2*fps;++frame) {
                fallbackNow=int64_t(frame)*1000000/fps;*binding.frameElapsed=1.f/fps;
                ok=SUCCEEDED((*binding.frameMove)(binding.application)) && ok;
                ok=(*binding.frameElapsed==1.f/fps) && ok;
            }
            for(size_t i=0;i<6;++i)
                ok=(std::abs(*native_layer_time::offsets[i]-((i%2?-.5:.25)+126.0*(*native_layer_time::increments[i])))<1e-7) && ok;
            ok=fallbackMoves==126 && !fallbackBadDelta && ok;
            std::printf("Updated-client fallback clouds at %d FPS: cumulative=%d, native ticks=%u\n",fps,ok,fallbackMoves);
        }
        first.update(false);ok=native_layer_time::installed && native_sfx_time::installed && state.owners==1 && ok;
        second.update(false);ok=!native_layer_time::installed && !native_sfx_time::installed && !state.owners && *binding.frameMove==binding.originalMove && ok;
    }
    for(size_t i=0;i<6;++i)*reinterpret_cast<float *>(layers.address(native_layer_time::References[8+i]))=phases[i];
    active=previousActive;*binding.lastTick=previousTick;*binding.elapsed=previousElapsed;*binding.frameElapsed=previousRenderElapsed;
    ok=replace(nativeMove) && ok;*singleton=previous;
    native_binding::Subset<native_sfx_time::RenderReferences> effects;
    if(!effects.discover(image))return false;
    auto *call=effects.address(native_sfx_time::RenderSites[0])+1;
    DWORD prior=0,unused=0;
    if(!VirtualProtect(call,1,PAGE_EXECUTE_READWRITE,&prior))return false;
    *call^=8;
    const auto invalidEffect=snapshot(image);
    const bool effectRejected=!native_sfx_time::installFallback();
    native_sfx_time::uninstall();
    ok=effectRejected && identical(invalidEffect) && ok;
    *call^=8;
    if(!VirtualProtect(call,1,prior,&unused))return false;
    // A changed cloud store must fail before applying any partial patch.
    auto *store=layers.address(0x2f8d94)+4;
    DWORD protection=0,ignored=0;
    if(!VirtualProtect(store,1,PAGE_EXECUTE_READWRITE,&protection))return false;
    const auto operand=*store;*store^=8;
    const auto corrupted=snapshot(image);
    const bool rejected=!native_layer_time::install();native_layer_time::uninstall();
    ok=rejected && identical(corrupted) && ok;*store=operand;
    ok=VirtualProtect(store,1,protection,&ignored) && ok;
    std::printf("Cloud fallback: independent discovery, shared owners, exact restoration, changed-store rejection=%d\n",ok);
    return ok;
}
}
int wmain(int argc,wchar_t **argv) {
    const bool presentationOnly=argc==3 && !wcscmp(argv[2],L"--presentation");
    const bool cloudFallback=argc==3 && !wcscmp(argv[2],L"--cloud-fallback");
    if(argc!=2 && !presentationOnly && !cloudFallback) { std::fprintf(stderr,"Usage: native-binding-test.exe <Homesickness PE copy> [--presentation|--cloud-fallback]\n");return 2; }
    auto image=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    if(!image) { std::fprintf(stderr,"Could not map supplied PE: Windows error %lu\n",GetLastError());return 3; }
    native_patch::imageOverride=image;
    std::printf("Mapped native PE at %p\n",static_cast<void *>(image));
    // A fresh DLL-style PE mapping has lazy copy-on-write data pages. A same-byte
    // volatile write makes them private before the protection baseline; reading
    // with ReadProcessMemory alone does not reliably materialize those pages.
    if(!materializeWritablePages(image) || snapshot(image).empty()) { std::fprintf(stderr,"Could not materialize mapped PE\n");native_patch::imageOverride=nullptr;FreeLibrary(image);return 4; }
    const auto before=snapshot(image);
    if(before.empty()) { std::fprintf(stderr,"Could not snapshot mapped PE\n");native_patch::imageOverride=nullptr;FreeLibrary(image);return 4; }
    if(cloudFallback) {
        // Force a future unrelated actor ABI mismatch on the otherwise supported
        // updated PE, so the real production fallback and cloud patch coexist.
        if(!native_binding::prepare(image))return 1;
        auto *actor=native_binding::cached.address(0x368500);
        DWORD protection=0,ignored=0;
        if(!VirtualProtect(actor,1,PAGE_EXECUTE_READWRITE,&protection))return 1;
        const auto opcode=*actor;*actor^=8;
        const auto incompatible=snapshot(image);
        bool ok=cloudFallbackRoundTrip(image) && identical(incompatible);
        *actor=opcode;ok=VirtualProtect(actor,1,protection,&ignored) && ok;
        ok=identical(before) && ok;
        native_patch::imageOverride=nullptr;FreeLibrary(image);
        if(ok)std::puts("PASS: updated-client FPS fallback preserves elapsed-time clouds at 30..1000 FPS; all PE bytes/protections restored; no game callback executed.");
        return ok?0:1;
    }
    if(presentationOnly) {
        const bool ok=presentationRoundTrip(image) && identical(before);
        native_patch::imageOverride=nullptr;FreeLibrary(image);
        if(ok)std::puts("PASS: presentation adapters relocated, ABI rejection retained, every mapped byte and protection restored; no game callback executed.");
        return ok?0:1;
    }
    if(!native_binding::prepare(image)) { std::fprintf(stderr,"Native ABI discovery rejected the supplied client\n");FreeLibrary(image);return 1; }
    auto *preview=native_binding::cached.address(0xdabd0);
    unsigned char previewCompare[7],previewNullBranch[2];
    std::memcpy(previewCompare,preview+5,sizeof(previewCompare));
    std::memcpy(previewNullBranch,preview-14,sizeof(previewNullBranch));
    const auto previewFlowPreserved=[&]() {
        return std::memcmp(previewCompare,preview+5,sizeof(previewCompare))==0 &&
            std::memcmp(previewNullBranch,preview-14,sizeof(previewNullBranch))==0;
    };
    Adapter adapters[]={
        {"animation",&native_animation::install,&native_animation::uninstall},
        {"mover",&native_mover::install,&native_mover::uninstall},
        {"mover legacy",&native_mover_legacy::install,&native_mover_legacy::uninstall},
        {"mover services",&native_mover_services::install,&native_mover_services::uninstall},
        {"SFX timing",&native_sfx_time::install,&native_sfx_time::uninstall},
        {"cloud-layer timing",&native_layer_time::install,&native_layer_time::uninstall},
        {"world",&native_world::install,&native_world::uninstall},
        {"camera",&native_camera::install,&native_camera::uninstall},
        {"application",&native_app::install,&native_app::uninstall},
        {"background loop",&native_background::install,&native_background::uninstall},
#ifdef FENB_BINDING_SFX
        {"SFX followers",&native_sfx_follow::install,&native_sfx_follow::uninstall},
#endif
    };
    bool ok=true;
    for(int cycle=0;cycle<2 && ok;++cycle) {
        size_t installed=0;
        for(auto &adapter:adapters) {
            const bool success=adapter.install();std::printf("Cycle %d: %s %s\n",cycle+1,adapter.name,success ? "installed" : "REJECTED");
            if(!success) { adapter.uninstall();ok=false;break; }++installed;
            if(adapter.install==&native_background::install && !backgroundEntrypointsInstalled()) { ok=false;break; }
            if(!previewFlowPreserved()) { std::fprintf(stderr,"Native preview branch/comparison was overwritten\n");ok=false;break; }
        }
        while(installed) adapters[--installed].uninstall();
        if(!identical(before)) ok=false;
    }
    if(ok) {
        ok=native_hybrid::install();std::printf("Central native hybrid install: %s\n",ok ? "accepted" : "REJECTED");
        ok=ok && previewFlowPreserved();
        native_hybrid::uninstall();if(!identical(before)) ok=false;
    }
    if(ok)ok=rejectionAndMutableData(image) && identical(before);
    if(ok)ok=presentationRoundTrip(image) && identical(before);
    if(ok)ok=fpsAndBackgroundRoundTrip(image) && identical(before);
    native_patch::imageOverride=nullptr;FreeLibrary(image);
    if(!ok) return 1;
    std::puts("All native bindings installed twice on an entrypoint-free PE mapping and restored every mapped byte and page protection. No native game callback was executed.");
    return 0;
}
