#pragma once
#include <windows.h>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <array>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <memory>

namespace performance::assets {
struct Stats {
    unsigned queued{}, warmed{}, bytesKiB{}, hits{}, evicted{}, failed{}, residentKiB{}, worlds{}, samples{},
        lands{};
};
namespace detail {
using Path = std::wstring;
struct Sample {
    std::uint64_t key = 0;
    int x = 0, z = 0;
};
struct World {
    Path base;
    int width, height, scale;
};
inline bool directory(const Path &path) {
    auto attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) &&
           !(attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE));
}
inline bool component(const Path &name) {
    return !name.empty() && name.size() < 90 &&
           name.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") ==
               Path::npos;
}
inline Path root() {
    wchar_t file[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, file, MAX_PATH);
    if (!n || n >= MAX_PATH)
        return {};
    Path path(file, n);
    return path.substr(0, path.find_last_of(L'\\'));
}
struct Handle {
    HANDLE value;
    void close() {
        if (value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
        value = INVALID_HANDLE_VALUE;
    }
    ~Handle() {
        close();
    }
};
struct Search {
    HANDLE value;
    ~Search() {
        if (value != INVALID_HANDLE_VALUE)
            FindClose(value);
    }
};
inline bool fixedRoot(const Path &path) {
    return path.size() > 3 && path[1] == L':' && path[2] == L'\\' &&
           GetDriveTypeW(path.substr(0, 3).c_str()) == DRIVE_FIXED && directory(path);
}
inline bool memoryAvailable() {
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) && m.ullAvailVirtual > 96ull * 1024 * 1024 &&
           m.ullAvailPhys > 512ull * 1024 * 1024;
}
// The file system cache supplies the data to the real client. Never hand a
// stale cached pointer back to the game or hold file handles across steps.
// The LRU records bytes requested, not guaranteed kernel page residency.
struct Recent {
    static constexpr unsigned limit = 12 * 1024 * 1024;
    struct Entry {
        Path file;
        unsigned bytes;
        ULONGLONG time;
    };
    std::vector<Entry> items;
    unsigned bytes = 0;
    bool contains(const Path &path, ULONGLONG now) {
        for (auto it = items.begin(); it != items.end(); ++it)
            if (it->file == path) {
                if (now - it->time > 30000) {
                    bytes -= it->bytes;
                    items.erase(it);
                    return false;
                }
                std::rotate(it, it + 1, items.end());
                return true;
            }
        return false;
    }
    unsigned put(const Path &path, unsigned length, ULONGLONG now) {
        if (length > limit)
            return 0;
        unsigned n = 0;
        while (items.size() >= 128 || bytes > limit - length) {
            bytes -= items.front().bytes;
            items.erase(items.begin());
            ++n;
        }
        items.push_back({path, length, now});
        bytes += length;
        return n;
    }
};
inline bool parse(const char *text, World &w) {
    int width = 0, height = 0, mpu = 4; // OLD_MPU for legacy worlds without a directive.
    for (const char *at = text; at && *at;) {
        int a = 0, b = 0;
        if (sscanf_s(at, " size %3d , %3d", &a, &b) == 2) {
            width = a;
            height = b;
        }
        const auto line = at + std::strspn(at, " \t");
        if (std::strncmp(line, "MPU", 3) == 0) {
            if (sscanf_s(line, "MPU %4d", &a) != 1)
                return false;
            mpu = a;
        }
        at = std::strchr(at, '\n');
        if (at)
            ++at;
    }
    if (width < 1 || width > 100 || height < 1 || height > 100 || mpu < 1 || mpu > 64)
        return false;
    // The supported .lnd format has a 129 x 129 height field.
    w.width = width;
    w.height = height;
    w.scale = 128 * mpu;
    return true;
}
inline const World *choose(const std::vector<World> &worlds, Sample s) {
    if (!s.key || s.x < 0 || s.z < 0)
        return nullptr;
    const World *match = nullptr;
    for (auto &w : worlds)
        if (s.x < w.width * w.scale && s.z < w.height * w.scale) {
            if (match)
                return nullptr;
            match = &w;
        }
    return match;
}
inline Path tile(const World &w, int x, int z) {
    if (x < 0 || z < 0 || x >= w.width || z >= w.height)
        return {};
    wchar_t suffix[20]{};
    swprintf_s(suffix, L"%02d-%02d", x, z);
    return w.base + suffix;
}
// Current cell and its neighbours are already due when the player enters.
// Warm only the next strip in the direction of travel.
inline std::vector<Path> ahead(const World &w, Sample prev, Sample cur) {
    std::vector<Path> paths;
    if (!prev.key || prev.key != cur.key)
        return paths;
    int x = cur.x / w.scale, z = cur.z / w.scale;
    int dx = cur.x - prev.x, dz = cur.z - prev.z;
    if (std::abs(dx) > w.scale / 2 || std::abs(dz) > w.scale / 2)
        return paths;
    auto push = [&](int i, int j) {
        auto p = tile(w, i, j);
        if (!p.empty())
            paths.push_back(std::move(p));
    };
    for (int dir : {0, 1, -1}) {
        if (dx)
            push(x + (dx > 0 ? 2 : -2), z + dir);
        if (dz)
            push(x + dir, z + (dz > 0 ? 2 : -2));
    }
    if (dx && dz)
        push(x + (dx > 0 ? 2 : -2), z + (dz > 0 ? 2 : -2));
    return paths;
}
struct Worker {
    using Count = std::atomic<unsigned>;
    Count queued{}, warmed{}, bytesKiB{}, hits{}, evicted{}, failed{}, residentKiB{}, worldCount{}, samples{},
        lands{};
    std::atomic<bool> running{true}, enabled{false};
    std::mutex guard;
    Sample sample{};
    unsigned stamp = 0, partialBytes = 0;
    std::vector<World> maps;
    std::vector<Path> common;
    std::array<char, 65536> block{};
    Recent recent;
    bool on() const {
        return running.load(std::memory_order_relaxed) && enabled.load(std::memory_order_relaxed);
    }
    Stats stats() const noexcept {
        return {queued, warmed, bytesKiB, hits, evicted, failed, residentKiB, worldCount, samples, lands};
    }
    void publish(Sample s) {
        std::unique_lock lock(guard, std::try_to_lock);
        if (lock.owns_lock()) {
            sample = s;
            ++stamp;
        }
    }
    static HANDLE open(const Path &path) {
        return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                           nullptr);
    }
    bool worldCatalog(const Path &base) {
        if (!directory(base))
            return false;
        WIN32_FIND_DATAW d{};
        Search search{FindFirstFileW((base + L"\\*").c_str(), &d)};
        if (search.value == INVALID_HANDLE_VALUE)
            return false;
        unsigned seen = 0;
        do {
            if (!on() || ++seen > 256)
                return false;
            if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !component(d.cFileName) ||
                (d.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE)))
                continue;
            World w{base + L"\\" + d.cFileName + L"\\" + d.cFileName};
            const Path path = w.base + L".wld";
            WIN32_FILE_ATTRIBUTE_DATA attr{};
            if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr))
                continue;
            if ((attr.dwFileAttributes &
                 (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_DIRECTORY)) ||
                attr.nFileSizeHigh || attr.nFileSizeLow > 8192)
                return false;
            Handle file{open(path)};
            DWORD read = 0;
            if (file.value == INVALID_HANDLE_VALUE ||
                !ReadFile(file.value, block.data(), 8192, &read, nullptr))
                return false;
            file.close();
            block[read] = 0;
            if (!parse(block.data(), w))
                return false;
            maps.push_back(std::move(w));
            Sleep(2);
        } while (FindNextFileW(search.value, &d));
        return GetLastError() == ERROR_NO_MORE_FILES && !maps.empty();
    }
    void avatars(const Path &base) {
        if (!directory(base))
            return;
        const bool textures = directory(base + L"\\Texture");
        // Common character resources with predictable companions. No bulk
        // crawl through the equipment catalog, archive guessing or ID tables.
        for (auto gender : {L"male", L"female"}) {
            Path actor = base + L"\\Mvr_" + gender;
            for (auto suffix : {L".chr", L"_GenWalk.ani", L"_GenStand.ani", L"_GenRun.ani"})
                common.push_back(actor + suffix);
        }
        for (unsigned n = 1; n <= 6; n++)
            for (auto gender : {L"male", L"female"})
                for (auto style : {L"Head", L"Hair"}) {
                    Path part = Path(L"\\Part_") + gender + style + L"0" + std::to_wstring(n);
                    common.push_back(base + part + L".o3d");
                    if (textures)
                        common.push_back(base + L"\\Texture" + part + L".dds");
                }
    }
    void warm(const Path &path) {
        if (!on() || path.size() >= MAX_PATH)
            return;
        auto now = GetTickCount64();
        if (recent.contains(path, now)) {
            ++hits;
            return;
        }
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr) ||
            attr.dwFileAttributes &
                (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_DIRECTORY) ||
            attr.nFileSizeHigh || !attr.nFileSizeLow || attr.nFileSizeLow > 2 * 1024 * 1024)
            return;
        ++queued;
        Handle file{open(path)};
        if (file.value == INVALID_HANDLE_VALUE) {
            ++failed;
            return;
        }
        DWORD remaining = attr.nFileSizeLow;
        while (remaining && on()) {
            DWORD len = std::min<DWORD>(remaining, sizeof block), n = 0;
            if (!ReadFile(file.value, block.data(), len, &n, nullptr) || n != len) {
                ++failed;
                return;
            }
            remaining -= n;
            partialBytes += n;
            bytesKiB += partialBytes / 1024;
            partialBytes %= 1024;
        }
        // Keep handles short-lived so the client can immediately reopen
        // a file with restrictive sharing. Throttle only after closing.
        file.close();
        for (DWORD i = sizeof block; i < attr.nFileSizeLow && on(); i += sizeof block)
            Sleep(8);
        if (!remaining) {
            evicted += recent.put(path, attr.nFileSizeLow, now);
            residentKiB = recent.bytes / 1024;
            ++warmed;
            if (path.ends_with(L".lnd"))
                ++lands;
        }
    }
    void run(Path base) {
        if (!fixedRoot(base) || !memoryAvailable())
            return;
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        avatars(base + L"\\Model");
        bool haveMaps = false;
        unsigned observed = 0;
        size_t initial = 0, cursor = 0;
        Sample prev{};
        std::vector<Path> pending;
        while (running) {
            if (!on()) {
                prev = {};
                pending.clear();
                cursor = 0;
                Sleep(50);
                continue;
            }
            if (!memoryAvailable()) {
                Sleep(100);
                continue;
            }
            Sample cur;
            unsigned seq;
            {
                std::lock_guard lock(guard);
                cur = sample;
                seq = stamp;
            }
            if (seq != observed) {
                observed = seq;
                if (cur.key)
                    ++samples;
                if (cur.key && !haveMaps) {
                    maps.clear();
                    haveMaps = worldCatalog(base + L"\\World");
                    if (!haveMaps) {
                        maps.clear();
                        haveMaps = on();
                    }
                    worldCount = unsigned(maps.size());
                }
                if (prev.key != cur.key) {
                    pending.clear();
                    cursor = 0;
                }
                if (auto w = choose(maps, cur)) {
                    if (std::abs(cur.x - prev.x) > w->scale / 2 || std::abs(cur.z - prev.z) > w->scale / 2) {
                        pending.clear();
                        cursor = 0;
                    }
                    auto fresh = ahead(*w, prev, cur);
                    if (!fresh.empty() && fresh != pending) {
                        pending = std::move(fresh);
                        cursor = 0;
                    }
                } else {
                    pending.clear();
                    cursor = 0;
                }
                prev = cur;
            }
            if (cursor < pending.size() * 2) {
                auto i = cursor++;
                warm(pending[i % pending.size()] + (i < pending.size() ? L".lnd" : L".dds"));
            } else if (initial < common.size())
                warm(common[initial++]);
            else {
                Sleep(40);
                continue;
            }
            Sleep(10);
        }
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
    }
};
}
class Cache {
    std::unique_ptr<detail::Worker> state;
    std::thread thread;
    ULONGLONG next = 0;
    bool unavailable = false;

  public:
    Cache() = default;
    Cache(const Cache &) = delete;
    ~Cache() {
        if (state)
            state->running = false;
        if (thread.joinable())
            thread.join();
    }
    Stats stats() const noexcept {
        return state ? state->stats() : Stats{};
    }
    template <class Environment> void frame(bool active, const Environment &env) noexcept {
        if (!active) {
            if (state)
                state->enabled = false;
            next = 0;
            return;
        }
        const auto now = GetTickCount64();
        if (unavailable || now < next)
            return;
        next = now + 250;
        try {
            if (!state) {
                state = std::make_unique<detail::Worker>();
                thread = std::thread([w = state.get()] {
                    try {
                        w->run(detail::root());
                    } catch (...) {
                        ++w->failed;
                    }
                });
            }
            float p[3]{};
            std::uint64_t key = 0;
            detail::Sample s{};
            if (env.playerPosition(p, &key) && key && p[0] >= 0 && p[2] >= 0 && p[0] < 1000000 &&
                p[2] < 1000000)
                s = {key, int(p[0]), int(p[2])};
            state->publish(s);
            state->enabled = true;
        } catch (...) {
            unavailable = true;
            if (state)
                state->enabled = false;
        }
    }
};
}
