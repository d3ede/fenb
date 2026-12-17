#include "../src/performance/performance.cpp"
#include "../src/performance/material_states.hpp"
namespace performance {
bool nativePoses() {
    return false;
}
}
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "user32.lib")
#include <fstream>
#include <cstdio>
#include <vector>
int wmain(int argc, wchar_t **argv) {
    if (argc != 2)
        return 2;
    std::ifstream file(argv[1], std::ios::binary);
    if (!file)
        return 3;
    std::vector<BYTE> bytes{std::istreambuf_iterator<char>(file), {}};
    if (bytes.size() < 4096)
        return 4;
    auto dos = (IMAGE_DOS_HEADER *)bytes.data();
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || dos->e_lfanew > 3500)
        return 5;
    auto nt = (IMAGE_NT_HEADERS *)(bytes.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386)
        return 6;
    auto sec = IMAGE_FIRST_SECTION(nt);
    if (nt->FileHeader.NumberOfSections > 32 ||
        ((BYTE *)(sec + nt->FileHeader.NumberOfSections) - bytes.data()) > long(bytes.size()))
        return 7;
    printf("D3D9 skin shader contract %u\n", unsigned(ns9::hasSkinLayout(bytes.data(), bytes.size())));
    const auto region = ns9::codeRegion(*nt);
    if (!region) {
        puts("No unambiguous native code section. D3D9 dynamic checks remain independent.");
        return 0;
    }
    sec = const_cast<IMAGE_SECTION_HEADER *>(region);
    {
        // Mutate only this private byte vector. Never change the supplied image.
        BYTE name[8];
        memcpy(name, sec->Name, 8);
        memcpy(sec->Name, "renamed!", 8);
        if (ns9::codeRegion(*nt) != sec)
            return 20;
        memcpy(sec->Name, name, 8);
        auto flags = sec->Characteristics;
        sec->Characteristics |= IMAGE_SCN_MEM_WRITE;
        if (ns9::codeRegion(*nt))
            return 21;
        sec->Characteristics = flags;
        auto extent = sec->Misc.VirtualSize;
        sec->Misc.VirtualSize = 0xffffffff;
        if (ns9::codeRegion(*nt))
            return 22;
        sec->Misc.VirtualSize = extent;
        if (nt->FileHeader.NumberOfSections > 1) {
            auto peer = IMAGE_FIRST_SECTION(nt);
            if (peer == sec)
                ++peer;
            auto previous = *peer;
            *peer = *sec;
            if (ns9::codeRegion(*nt))
                return 23;
            *peer = previous;
        }
        printf("PASS section rename, writable rejection, bounds and ambiguous sections\n");
        unsigned n = (std::min)(sec->SizeOfRawData, sec->Misc.VirtualSize);
        if (sec->PointerToRawData >= bytes.size() || bytes.size() - sec->PointerToRawData < n)
            return 8;
        auto text = bytes.data() + sec->PointerToRawData;
        ns9::Sites sites;
        sites.base = nt->OptionalHeader.ImageBase;
        sites.last = sites.base + nt->OptionalHeader.SizeOfImage;
        sites.start = (uintptr_t)text;
        sites.end = sites.start + n;
        sites.scanLoops();
        auto m = skeleton::locate(text, n, sites.base);
        unsigned strips = 0;
        for (unsigned j = 0; j < sites.used; ++j)
            strips += sites.entries[j].kind == ns9::Kind::Strip;
        printf("palette loops %u strips %u pose function %u pose calls %u\n", sites.used - strips, strips,
               unsigned(!!m.function), unsigned(!!m.model[0]) + unsigned(!!m.model[1]));
        if (m.function) {
            auto off = m.function - text;
            std::vector<BYTE> copy(text, text + n);
            auto relocated = skeleton::locate(copy.data(), n, sites.base + 0x10000);
            if (relocated.function != copy.data() + off)
                return 10;
            copy[off] ^= 0xff;
            if (skeleton::locate(copy.data(), n, sites.base).function)
                return 11;
            copy.assign(text, text + n);
            copy.insert(copy.end(), text, text + n);
            if (skeleton::locate(copy.data(), unsigned(copy.size()), sites.base).function)
                return 12;
            puts("PASS relocation, changed input, ambiguous match");
        }
        return 0;
    }
    return 9;
}
