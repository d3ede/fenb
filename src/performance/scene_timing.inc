// Inside optimization_detail. World timing has no dependency on an actor,
// pet or SFX layout. It never rewrites the list, comparator or visibility.
struct SceneTiming {
    Render draw = nullptr;
    unsigned char *calls[2]{};
    Sort sort = nullptr;
    unsigned char *sortSite = nullptr;
    native_patch::Set drawHooks, sortHook;
    bool connected = false, sorted = false, attempted = false;
    void update(bool enable);
    bool locate(HMODULE module) {
        if (!module || !FENB_NATIVE_X86_ASM)
            return false;
        client_detail::Image scan(module);
        auto *base = reinterpret_cast<unsigned char *>(module);
        const auto a = scan.find("FF 75 B4 8B CF E8 ?? ?? ?? ?? 8B 4D FC 5F 5E 33 CD 5B");
        const auto b = scan.find("FF 74 24 1C 8B CE E8 ?? ?? ?? ?? 8B 46 ?? 89 44 24 38 E8");
        if (!a || !b)
            return false;
        const DWORD render = a + 10 + scan.value(a + 6);
        if (render != b + 11 + scan.value(b + 7) ||
            !scan.bytes(render, "53 8B DC 83 EC 08 83 E4 F8 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 6A FF") ||
            !scan.bytes(render + 37, "81 EC ?? ?? 00 00"))
            return false;
        const DWORD local = scan.value(render + 39);
        if (!local || local > 4096 || local % 4)
            return false;
        const auto dispatch =
            findInside(scan, render, 8192, "8B 85 ?? ?? ?? ?? 8B CE FF 70 ?? 8B 06 FF 50 24 47 3B 3D");
        const auto offset = scan.value(b + 13) & 255;
        if (!dispatch || !offset || offset % 4 || (scan.value(dispatch + 10) & 255) != offset)
            return false;
        calls[0] = base + a + 5;
        calls[1] = base + b + 6;
        draw = reinterpret_cast<Render>(base + render);

        // Only a bounded list ending at the same count and publication data
        // is the actor sort. Other sorts in the render method are unrelated.
        DWORD limit = findInside(scan, render, 8192,
                                 "81 3D ?? ?? ?? ?? 88 13 00 00 0F 8D ?? ?? ?? ?? 8B 86 78 01 00 00");
        if (!limit)
            limit = findInside(
                scan, render, 8192,
                "81 3D ?? ?? ?? ?? 88 13 00 00 C7 86 B8 02 00 00 00 00 00 00 0F 8D ?? ?? ?? ?? 8B 86 78 01 00 00");
        const DWORD s = findInside(
            scan, limit, 512,
            "6A 04 FF 35 ?? ?? ?? ?? 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 35 ?? ?? ?? ?? 83 C4 10 33 D2 85 F6");
        if (!s || s >= dispatch || !scan.bytes(s - 5, "68"))
            return true;
        const auto publish = findInside(
            scan, s + 18, 64, "8B 04 95 ?? ?? ?? ?? 8D 0C 95 ?? ?? ?? ?? 42 89 88 94 01 00 00 3B D6 7C E7");
        const DWORD target = s + 18 + scan.value(s + 14), compare = scan.relative(scan.value(s - 4));
        const DWORD count = scan.relative(scan.value(s + 4)), data = scan.relative(scan.value(s + 9));
        if (!publish || !count || !data || !compare || scan.relative(scan.value(limit + 2)) != count ||
            scan.relative(scan.value(s + 20)) != count || scan.relative(scan.value(publish + 3)) != data ||
            scan.relative(scan.value(publish + 10)) != data ||
            !scan.section(data, 5000 * sizeof(void *), IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE) ||
            !scan.section(count, sizeof(int), IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE) ||
            !scan.bytes(compare, "55 8B EC 8B 45 08 8B 08 8B 45 0C 8B 00 F3 0F 10 80 CC 02 00 00") ||
            !scan.bytes(target, "8B FF 55 8B EC 81 EC 18 01 00 00 A1 ?? ?? ?? ?? 33 C5 89 45 FC 8B 45 08"))
            return true;
        sort = reinterpret_cast<Sort>(base + target);
        sortSite = base + s + 13;
        return true;
    }
};
