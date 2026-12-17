// The standard modloader can expose compatible D3D9 geometry even when neither
// the pose ABI nor the timing layout is recognized.
inline bool hasSkinLayout(const BYTE *section, size_t bytes) {
    if (!section || bytes < 96)
        return false;
    const auto *cursor = section;
    const auto *end = section + bytes;
    while (end - cursor >= 6) {
        auto p = static_cast<const BYTE *>(memchr(cursor, 'v', size_t(end - cursor - 5)));
        if (!p)
            break;
        cursor = p + 1;
        if (memcmp(p, "vs.1.1", 6) && memcmp(p, "vs_1_1", 6))
            continue;
        auto n = size_t(end - p);
        if (n > 4096)
            n = 4096;
        auto z = static_cast<const BYTE *>(memchr(p, 0, n));
        if (z)
            n = size_t(z - p);
        auto has = [&](const char *token) {
            const auto len = strlen(token);
            for (size_t j = 0; j + len <= n; j++)
                if (p[j] == *token && !memcmp(p + j, token, len))
                    return true;
            return false;
        };
        if (has("dcl_blendweight") && has("dcl_blendindices") && has("dcl_normal") && has("dcl_texcoord") &&
            has("m4x3") && has("c[a0.x]"))
            return true;
    }
    return false;
}
inline bool skinLayout() {
    __try {
        auto image = reinterpret_cast<const BYTE *>(GetModuleHandleW(nullptr));
        auto nt = (const IMAGE_NT_HEADERS *)(image + ((const IMAGE_DOS_HEADER *)image)->e_lfanew);
        auto sec = IMAGE_FIRST_SECTION(nt);
        for (unsigned j = 0; j < nt->FileHeader.NumberOfSections; j++, sec++) {
            if (!(sec->Characteristics & IMAGE_SCN_MEM_READ) ||
                (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE))
                continue;
            if (sec->VirtualAddress <= nt->OptionalHeader.SizeOfImage &&
                sec->Misc.VirtualSize <= nt->OptionalHeader.SizeOfImage - sec->VirtualAddress &&
                hasSkinLayout(image + sec->VirtualAddress, sec->Misc.VirtualSize))
                return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return false;
}
