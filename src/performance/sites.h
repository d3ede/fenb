#pragma once
#include <intrin.h>
namespace ns9 {
enum class Kind { None, StackLimit, BxLimit, LocalLimit, BxLeft, DiLeft, Strip };
struct Site {
    const BYTE *ret = nullptr;
    Kind kind = Kind::None;
    void **multiply = nullptr;
    void **transpose = nullptr;
    bool local = false;
};
// Do not key code discovery to a linker-assigned section name. An
// ambiguous or malformed executable range disables only the native fast path.
inline const IMAGE_SECTION_HEADER *codeRegion(const IMAGE_NT_HEADERS &nt) {
    auto section = IMAGE_FIRST_SECTION(&nt);
    const IMAGE_SECTION_HEADER *found = nullptr;
    const auto limit = nt.OptionalHeader.SizeOfImage;
    for (unsigned i = 0; i < nt.FileHeader.NumberOfSections; i++, section++) {
        constexpr DWORD required = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_EXECUTE;
        if ((section->Characteristics & required) != required ||
            (section->Characteristics & (IMAGE_SCN_MEM_DISCARDABLE | IMAGE_SCN_MEM_WRITE)))
            continue;
        const auto addr = section->VirtualAddress, size = section->Misc.VirtualSize;
        if (!addr || addr > limit || size > limit - addr || !size || found)
            return nullptr;
        found = section;
    }
    return found;
}
struct Sites {
    Site entries[16]{};
    unsigned used = 0;
    uintptr_t start = 0, end = 0, base = 0, last = 0;
    bool code(uintptr_t x) const {
        return x >= start && x < end;
    }
    static DWORD word(const BYTE *p) {
        DWORD v;
        memcpy(&v, p, 4);
        return v;
    }
    void **target(const BYTE *p, bool local) const {
        if (local) {
            if (p[-1] != 0xe8)
                return nullptr;
            auto t = uintptr_t(p + 4) + word(p);
            if (!code(t) || end - t < 6)
                return nullptr;
            const auto thunk = (const BYTE *)t;
            if (thunk[0] != 0xff || thunk[1] != 0x25)
                return nullptr;
            p = thunk + 2;
        } else if (p[-2] != 0xff || p[-1] != 0x15)
            return nullptr;
        auto x = word(p);
        if (x < base || x > last - 4 || (x & 3))
            return nullptr;
        return (void **)x;
    }
    bool valid(const Site &s) const {
        if (s.kind == Kind::Strip)
            return true;
        void *a = *s.multiply;
        void *b = *s.transpose;
        if (s.local)
            return code(uintptr_t(a)) && code(uintptr_t(b)) && a != b;
        return a && b && (a == (void *)motion::nativeMul || a == (void *)&motion::multiply) &&
               (b == (void *)motion::nativeTr || b == (void *)&motion::transpose);
    }
    void scan() {
        auto image = (const BYTE *)GetModuleHandleW(nullptr);
        if (!image)
            return;
        auto nt = (const IMAGE_NT_HEADERS *)(image + ((const IMAGE_DOS_HEADER *)image)->e_lfanew);
        base = uintptr_t(image);
        last = base + nt->OptionalHeader.SizeOfImage;
        if (const auto sec = codeRegion(*nt)) {
            start = base + sec->VirtualAddress;
            end = start + sec->Misc.VirtualSize;
            if (start < base || end <= start || end > last || end - start < 200)
                return;
            scanLoops();
        }
    }
#include "loop_match.inc"
    const Site *find(const void *pc) const {
        for (unsigned i = 0; i < used; i++)
            if (entries[i].ret == pc)
                return &entries[i];
        return nullptr;
    }
};
#include "mesh_layout.inc"
inline Sites sites;
inline bool discover() {
    __try {
        sites.scan();
        return sites.end > sites.start &&
               (sites.used ||
                skeleton::locate((BYTE *)sites.start, unsigned(sites.end - sites.start), sites.base)
                    .function);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        sites = {};
        return false;
    }
}
inline UINT remaining(const Site &s, UINT index, const float *rows, const void *retSlot, UINT bx, UINT di) {
    __try {
        if (!sites.valid(s))
            return 0;
        auto tib = reinterpret_cast<NT_TIB *>(NtCurrentTeb());
        auto low = uintptr_t(tib->StackLimit), high = uintptr_t(tib->StackBase);
        if (uintptr_t(rows) < low + 0x58 || uintptr_t(rows) > high - 64 || uintptr_t(retSlot) < low ||
            uintptr_t(retSlot) > high - 48)
            return 0;
        switch (s.kind) {
        case Kind::StackLimit:
            return *(const UINT *)((const BYTE *)retSlot + 20 + 0x18) - index;
        case Kind::LocalLimit:
            return *(const UINT *)((uintptr_t)rows - 0x58) - index;
        case Kind::BxLimit:
            return bx - index;
        case Kind::BxLeft:
            return bx;
        case Kind::DiLeft:
            return di;
        default:
            return 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
}
