// Offline ABI inspection only. No UI, entry point, patches or game callbacks.
#include "../src/fps_limiter.hpp"
#include "../src/native_binding.hpp"
#include <cstdio>

void Log(const char *) {}
int wmain(int argc, wchar_t **argv) {
    if (argc != 2)
        return 2;
    auto m = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!m)
        return 3;
    auto binding = fps_detail::InspectImage(m);
    bool native = native_binding::prepare(m);
    printf("FENB limiter layout=%d hybrid layout=%d\n", bool(binding), native);
    using native_binding::Part;
    constexpr const char *names[] = {"core",    "background", "controls", "camera",   "preview",
                                     "receive", "clouds",     "effects",  "followers"};
    static_assert(std::size(names) == size_t(Part::Count));
    printf("native components");
    for (size_t i = 0; i < std::size(names); i++)
        printf(" %s=%d", names[i], native_binding::cached.ready(Part(i)));
    puts("");
    // The singleton and its vtable may only exist after client initialization.
    // Do not turn a missing offline instance into a successful unlock verdict.
    FreeLibrary(m);
    return 0;
}
