#include "../src/common.hpp"
#include "../src/performance/asset_prefetch.hpp"
#include <cstdio>

using namespace performance::assets;
namespace d = performance::assets::detail;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "failed at line %d: %s\n", __LINE__, #x);                                   \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (false)
struct TestEnv {

    bool playerPosition(float (&)[3], std::uint64_t *) const {
        return false;
    }
};

int wmain(int argc, wchar_t **argv) {
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    d::World a{L"a"}, b{L"b"};
    CHECK(!d::parse("size 0,1", a));
    CHECK(!d::parse("size 2,1\nMPU 0", a));
    CHECK(!d::parse("size 2,1\nMPU broken", a));
    CHECK(d::parse("//header\nsize 2, 1", a) && a.scale == 512);
    CHECK(d::parse("size 5, 6\nMPU 2\n", b) && b.scale == 256);
    std::vector<d::World> m{a, b};
    CHECK(!d::choose(m, {2, 0, 0}));
    CHECK(!d::choose(m, {2, -1, 50}));
    CHECK(d::choose(m, {2, 0, 600}) == &m[1]);
    CHECK(!d::choose(m, {0, 0, 600}));
    CHECK(!d::choose(m, {2, 5000, 600}));
    CHECK(d::ahead(b, {1, 123, 600}, {2, 124, 600}).empty());
    CHECK(d::ahead(b, {2, 123, 600}, {2, 452, 600}).empty());
    auto strip = d::ahead(b, {2, 123, 600}, {2, 124, 600});
    CHECK(strip.size() == 3 && strip.front() == L"b02-02");
    CHECK(d::ahead(b, {2, 123, 600}, {2, 124, 601}).size() == 6);
    CHECK(d::ahead(b, {2, 123, 600}, {2, 120, 600}).empty());
    CHECK(!d::component(L"..") && !d::component(L"a\\b"));
    d::Recent r;
    for (int i = 0; i < 128; ++i)
        CHECK(!r.put(std::to_wstring(i), 1024, 0));
    CHECK(r.contains(L"0", 2) && r.put(L"+", 1, 3) == 1 && !r.contains(L"1", 4));
    CHECK(!r.contains(L"0", 30001));
    CHECK(r.put(L"big", r.limit, 5) == 127 && r.bytes == r.limit && r.items.size() == 1);
    {
        Cache c;
        TestEnv env;
        c.frame(false, env);
        CHECK(!c.stats().queued);
        c.frame(true, env);
        c.frame(false, env);
    }
    if (argc == 1) {
        std::puts("unit tests passed");
        return 0;
    }
    d::Worker w;
    w.enabled = true;
    w.publish({1, 6960, 3240});
    std::thread worker([&] { w.run(argv[1]); });
    ULONGLONG start = GetTickCount64();
    while (!w.stats().worlds && GetTickCount64() - start < 3000)
        Sleep(10);
    w.publish({1, 6965, 3240});
    while (GetTickCount64() - start < 3500)
        Sleep(30);
    w.enabled = false;
    Sleep(100);
    auto n = w.stats().bytesKiB;
    w.publish({1, 6965, 3246});
    Sleep(150);
    w.running = false;
    worker.join();
    auto s = w.stats();
    unsigned land = 0, tex = 0;
    for (auto &e : w.recent.items) {
        if (e.file.ends_with(L".lnd"))
            ++land;
        if (e.file.ends_with(L".dds"))
            ++tex;
    }
    std::printf("worlds=%u queued=%u warmed=%u failed=%u bytesKiB=%u recentKiB=%u land=%u tex=%u\n", s.worlds,
                s.queued, s.warmed, s.failed, s.bytesKiB, s.residentKiB, land, tex);
    CHECK(n == s.bytesKiB && s.worlds && s.warmed && s.failed == 0 && s.residentKiB <= 12288);
    CHECK(land == 3 && tex >= 3 && s.samples >= 2 && s.lands == land);
    w.running = true;
    w.enabled = true;
    auto first = w.recent.items.front().file;
    w.warm(first);
    CHECK(w.stats().hits == s.hits + 1 && w.stats().bytesKiB == s.bytesKiB);
    std::puts("asset tests passed");
}
