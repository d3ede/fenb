// Describe the renderer contract, not the file that contains it.
// A phase in XMM3, one 64-byte result per bone, two 68-byte
// channel cursors, a 232-byte hierarchy cursor and the interpolation math.
struct Variant {
    bool xmm;
};
inline constexpr Variant registerPhase{true};
struct Match {
    BYTE *function{};
    BYTE *model[2]{};
    const Variant *abi{};
};
inline DWORD readWord(const BYTE *p) {
    DWORD v;
    memcpy(&v, p, 4);
    return v;
}
inline bool modelCall(const BYTE *at, bool reg) {
    // Four pushes from the same model, with the original motion in EAX.
    auto left = at - 32;
    if (reg && memcmp(left, "\xf3\x0f\x11\x04\x24\x8b\xca", 7))
        return false;
    if (!reg)
        return false; // no inferred stack ownership without a verified call convention
    if (left[19] != 0x50)
        return false;
    unsigned tag = left[8];
    if ((tag & 0xf8) != 0xb0 || (tag & 7) == 4)
        return false;
    for (int pos : {7, 13, 20, 26}) {
        if (left[pos] != 0xff || left[pos + 1] != tag)
            return false;
        unsigned arg = readWord(left + pos + 2);
        if (arg > 4096 || (arg & 3) || !arg)
            return false;
    }
    auto anchor = readWord(left + 15), next = readWord(left + 22), dest = readWord(left + 28);
    return anchor == next + 16 && dest == anchor + 4 && readWord(left + 9) < next;
}
inline const Variant *contract(const BYTE *f, unsigned avail) {
    if (avail < 800 || memcmp(f, "\x55\x8b\xec\x81\xec", 5))
        return nullptr;
    unsigned locals = readWord(f + 5);
    if (locals < 192 || locals > 2048 || (locals & 3))
        return nullptr;
    bool count = false, tree = false, phase = false, convert = false, parent = false;
    unsigned chan = 0, advance = 0, hierarchy = 0, matrix = 0;
    DWORD group[20]{};
    unsigned calls = 0;
    unsigned end = avail < 2200 ? avail : 2200;
    for (unsigned j = 9; j + 8 < end; j++) {
        const auto *p = f + j;
        if (j < 160 && p[0] == 0x8b && (p[1] & 0xc7) == 0x41) {
            count |= p[2] == offsetof(Clip, bones);
            tree |= p[2] == offsetof(Clip, hierarchy);
            chan += p[2] == offsetof(Clip, channels);
        }
        if (j < 160 && p[0] == 0x0f && p[1] == 0x28 && (p[2] & 0xc7) == 0xc3)
            phase = true;
        if (j < 160 && p[0] == 0xf3 && p[1] == 0x0f && p[2] == 0x2c && (p[3] & 0xc7) == 0xc3)
            convert = true;
        if (p[0] == 0xc1 && (p[1] & 0xf8) == 0xe0 && p[2] == 6)
            parent = true;
        if (p[0] == 0x81 && (p[1] & 0xf8) == 0xc0 && readWord(p + 2) == 232)
            ++hierarchy;
        if (p[0] == 0x83 && (p[1] & 0xf8) == 0xc0) {
            if (p[2] == 68)
                ++advance;
            if (p[2] == 64)
                ++matrix;
        }
        if (p[0] == 0xff && p[1] == 0x15) {
            if (calls >= 20)
                return nullptr;
            group[calls++] = readWord(p + 2);
            j += 5;
            continue;
        }
        if (j < 750 || memcmp(p, "\x8b\xe5\x5d\xc2\x18\x00", 6))
            continue;
        if (!phase || !convert || !count || !tree || chan < 2 || !parent || !hierarchy || advance < 2 ||
            !matrix)
            return nullptr;
        // Same math operation must call the same import. Actual module and IAT addresses may move.
        // Slerp, translation, rotation, rotation-to-quaternion, multiply.
        constexpr char seq[] = "SSTRQSQSQSTRMM";
        if (calls != sizeof(seq) - 1)
            return nullptr;
        for (unsigned a = 0; a < calls; ++a) {
            if (!group[a] || (group[a] & 3))
                return nullptr;
            for (unsigned b = 0; b < a; ++b)
                if ((seq[a] == seq[b]) != (group[a] == group[b]))
                    return nullptr;
        }
        return &registerPhase;
    }
    return nullptr;
}
inline Match locate(BYTE *text, unsigned bytes, uintptr_t) {
    Match found{};
    if (!text || bytes < 800)
        return found;
    for (unsigned i = 0; i + 800 <= bytes; i++) {
        if (text[i] != 0x55)
            continue;
        auto abi = contract(text + i, bytes - i);
        if (!abi)
            continue;
        if (found.function)
            return {};
        found.function = text + i;
        found.abi = abi;
    }
    if (!found.function)
        return {};
    unsigned n = 0;
    for (unsigned i = 32; i + 5 <= bytes; i++) {
        if (text[i] != 0xe8 || uintptr_t(text + i + 5) + readWord(text + i + 1) != uintptr_t(found.function))
            continue;
        if (!modelCall(text + i, found.abi->xmm))
            continue;
        if (n == 2)
            return {};
        found.model[n++] = text + i;
    }
    return found;
}
