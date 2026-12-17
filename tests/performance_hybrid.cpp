// Map a disposable image as data. No executable entry point or client callback runs.
#define FENB_ENGINE_OPTIMIZATIONS
#include "../src/performance/performance.cpp"
#include "../src/native_hybrid.hpp"
#include <cstdio>
#include <vector>
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "winmm.lib")
namespace performance {
bool nativePoses() {
    return false;
}
}
void Log(const char *) {}
int wmain(int argc, wchar_t **argv) {
    if (argc != 2)
        return 2;
    HMODULE module = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!module)
        return 3;
    native_patch::imageOverride = module;
    auto base = reinterpret_cast<BYTE *>(module);
    auto nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned j = 0; j < nt->FileHeader.NumberOfSections; j++, sec++) {
        if (memcmp(sec->Name, ".text\0", 6))
            continue;
        auto text = base + sec->VirtualAddress;
        auto size = sec->Misc.VirtualSize;
        auto &sites = ns9::sites;
        sites.base = uintptr_t(base);
        sites.last = sites.base + nt->OptionalHeader.SizeOfImage;
        sites.start = uintptr_t(text);
        sites.end = sites.start + size;
        sites.scanLoops();
        auto before = std::vector<BYTE>(text, text + size);
        if (!native_hybrid::install())
            return 4;
        auto m = skeleton::locate(text, size, sites.base);
        const bool same = m.function && m.function == native_animation::boneEntry;
        skeleton::connect(text, size, sites.base);
        unsigned calls = 0;
        for (unsigned i = 0; i < 2; ++i) {
            if (m.model[i] && memcmp(m.model[i], &before[m.model[i] - text], 5))
                ++calls;
            skeleton::links[i].clear();
        }
        native_hybrid::uninstall();
        bool restored = !memcmp(text, before.data(), size);
        printf("FENB native hybrid + render cache, same sampler=%d, connected calls=%u, restored=%d\n", same,
               calls, restored);
        return same && calls == 2 && restored ? 0 : 5;
    }
    return 6;
}
