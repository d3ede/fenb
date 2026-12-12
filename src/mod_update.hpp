#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace mod_update {
// flyff-modloader f2, optional update ABI v1. The loader owns this structure.
inline constexpr std::uint32_t Abi = 1;
struct Info {
    std::uint32_t size;
    std::uint32_t abi;
    std::uint64_t build;
    wchar_t manifestUrl[2048];
};
static_assert(sizeof(Info) == 4112 && offsetof(Info, manifestUrl) == 16);
using GetInfo = BOOL (WINAPI *)(Info *);

inline constexpr wchar_t ManifestUrl[] =
    L"https://github.com/d3ede/fenb/releases/latest/download/FENB-mod-update.ini";
}
