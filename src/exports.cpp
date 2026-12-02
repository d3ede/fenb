#include "proxy.hpp"
#include "mod_layout.hpp"
#include <cstdio>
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
extern "C" void WINAPI FlyffMod_WrapDirect3D9(IDirect3D9** result) {Adopt(result,nullptr);}
extern "C" void WINAPI FlyffMod_WrapDirect3D9Ex(IDirect3D9Ex** result) {Adopt(result,nullptr);}
