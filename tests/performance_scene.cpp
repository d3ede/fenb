#define FENB_ENGINE_OPTIMIZATIONS
#include "../src/optimization.cpp"
#include <cstdio>
void Log(const char *) {}
#define VERIFY(x)                                                                                            \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "FAIL line %d\n", __LINE__);                                                \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
int wmain(int argc, wchar_t **argv) {
    const bool readOnly = argc == 3 && !wcscmp(argv[2], L"--inspect");
    if (argc != 2 && !readOnly)
        return 2;
    auto module = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    VERIFY(module);
    native_patch::imageOverride = module;
    optimization_detail::SceneTiming p;
    if (readOnly) {
        const bool ok = p.locate(module);
        printf("timing world=%d sort=%d\n", int(ok && p.draw), int(ok && p.sort));
        FreeLibrary(module);
        return 0;
    }
    VERIFY(p.locate(module) && p.draw && p.sort);
    unsigned char before[3][5]{};
    auto same = [&](unsigned i) { return !memcmp(before[i], i == 2 ? p.sortSite : p.calls[i], 5); };
    for (unsigned i = 0; i < 3; i++)
        memcpy(before[i], i == 2 ? p.sortSite : p.calls[i], 5);
    for (int loop = 0; loop < 2; loop++) {
        p.update(true);
        VERIFY(p.connected && p.sorted && !same(0) && !same(1) && !same(2));
        p.update(false);
        VERIFY(!p.connected && !p.sorted && same(0) && same(1) && same(2));
    }
    auto mutate = [](BYTE *at) {
        DWORD a, b;
        if (!VirtualProtect(at, 1, PAGE_EXECUTE_READWRITE, &a))
            return false;
        *at ^= 4;
        return bool(VirtualProtect(at, 1, a, &b));
    };
    VERIFY(mutate(p.sortSite + 1));
    optimization_detail::SceneTiming changed;
    VERIFY(changed.locate(module) && changed.draw && !changed.sort);
    p.update(true);
    VERIFY(p.connected && !p.sorted);
    p.update(false);
    VERIFY(mutate(p.sortSite + 1) && same(2));
    VERIFY(mutate(p.calls[1] + 1));
    optimization_detail::SceneTiming mismatch;
    VERIFY(!mismatch.locate(module));
    p.update(true);
    VERIFY(!p.connected && !p.sorted && same(0) && same(2));
    VERIFY(mutate(p.calls[1] + 1) && same(1));
    FreeLibrary(module);
    puts(
        "PASS independent world/sort timing, restore twice, changed sort isolated, divergent render targets rejected");
}
