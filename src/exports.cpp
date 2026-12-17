#include "proxy.hpp"
#include "performance/performance.hpp"
#include "mod_layout.hpp"
#include "mod_update.hpp"
#include "version.hpp"
#include <cstdio>
#include <cstring>
namespace { HMODULE selfModule=nullptr; }
std::wstring ModuleDirectory() {
    wchar_t file[32768]{};GetModuleFileNameW(selfModule,file,32768);
    return FENBDataDirectory(file).wstring()+L"\\";
}
void Log(const char* text) {
    const auto path=ModuleDirectory()+L"FENB.log";
    if(auto* output=_wfopen(path.c_str(),L"ab")) {fprintf(output,"%s\n",text);fclose(output);}
}
// Do not initialize graphics, load libraries or wait under the loader lock.
BOOL WINAPI DllMain(HINSTANCE module,DWORD reason,LPVOID) {
    if(reason==DLL_PROCESS_ATTACH) {selfModule=module;DisableThreadLibraryCalls(module);}
    return TRUE;
}
// ABI v1 consumes one owned factory reference and replaces it in place.
extern "C" void WINAPI FlyffMod_WrapDirect3D9(IDirect3D9** result) {
    Adopt(result,nullptr);
#ifdef FENB_ENGINE_OPTIMIZATIONS
    performance::wrap(result, AttachProxyView);
#endif
}
extern "C" void WINAPI FlyffMod_WrapDirect3D9Ex(IDirect3D9Ex** result) {
    Adopt(result,nullptr);
#ifdef FENB_ENGINE_OPTIMIZATIONS
    if(result && *result) performance::initializeInput();
#endif
}

extern "C" BOOL WINAPI FlyffMod_GetUpdateInfo(mod_update::Info *info) noexcept {
#if defined(FENB_DIAGNOSTICS) || defined(FENB_POSE_PROFILE) || defined(FENB_FRAME_PROFILE)
    // Keep diagnostic installations on their explicitly selected binary.
    (void)info;
    return FALSE;
#else
    if (!info || info->size != sizeof(*info) || info->abi != mod_update::Abi)
        return FALSE;

    static_assert(FENBUpdateBuild > 0);
    static_assert(sizeof(mod_update::ManifestUrl) <= sizeof(info->manifestUrl));
    info->build = FENBUpdateBuild;
    std::memcpy(info->manifestUrl, mod_update::ManifestUrl, sizeof(mod_update::ManifestUrl));
    return TRUE;
#endif
}
