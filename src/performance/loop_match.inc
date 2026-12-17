void scanLoops() {
    used = 0;
    if (end <= start || end - start < 256)
        return;
    for (auto i = start + 176; i + 32 < end; i++) {
        auto ret = (const BYTE *)i;
        if (ret[-6] != 0xff || (ret[-5] & 0xf8) != 0x90 || ret[-3] != 1 || ret[-2] || ret[-1])
            continue;
        if (ret[-4] == 0x4c) {
            // Consecutive 64-triangle strips with a 16-byte vertex and the two-vertex overlap.
            if (!memcmp(ret - 16, "\x8b\x06\x6a\x10\x53\x6a\x40\x6a\x05\x56\xff\x90\x4c\x01\x00\x00", 16) &&
                !memcmp(ret, "\x81\xc3\x00\x04\x00\x00\x83\xef\x01\x75\xe5", 11) && used < 16)
                entries[used++] = {ret, Kind::Strip};
            continue;
        }
        if (ret[-4] != 0x78)
            continue;
        Kind kind = Kind::None;
        // Establish the induction variable and its exact upper bound. Never infer a
        // stack location from loop length. Reject unknown register allocations.
        const BYTE *begin = nullptr;
        for (int n = 5; n <= 24; ++n) {
            const BYTE *j = ret + n;
            auto back = (j[0] == 0x7c)                   ? int64_t(int8_t(j[1])) + 2
                        : (j[0] == 0x0f && j[1] == 0x8c) ? int64_t(int32_t(word(j + 2))) + 6
                                                         : 0;
            if (back >= -n - 60 || back < -n - 164)
                continue;
            if (n >= 9 && !memcmp(j - 5, "\x46\x3b\x74\x24\x18", 5))
                kind = Kind::StackLimit;
            else if (n >= 9 && (j[-9] == 0x46 || j[-9] == 0x47) && j[-8] == 0x8b && j[-2] == 0x3b &&
                     ((j[-9] == 0x46 && j[-1] == 0xf3) || (j[-9] == 0x47 && j[-1] == 0xfb)))
                kind = Kind::BxLimit;
            else if (n >= 7 && !memcmp(j - 7, "\x43\x3b\x9d\x60\xff\xff\xff", 7))
                kind = Kind::LocalLimit;
            if (kind != Kind::None) {
                begin = j + back;
                break;
            }
        }
        if (!begin)
            continue;
        bool three = false, tripled = false;
        for (auto p = ret - 24; p < ret - 7; ++p) {
            if (p[0] == 0x6a && p[1] == 3)
                three = true;
            if (p[0] == 0x8d && p[1] == 4 && (p[2] == 0x76 || p[2] == 0x7f || p[2] == 0x5b) && p[3] == 0x50)
                tripled = true;
        }
        if (!three || !tripled)
            continue;
        void **imports[2]{};
        unsigned k = 0;
        for (auto p = begin; p < ret - 11; p++) {
            if (p[0] != 0xff || p[1] != 0x15)
                continue;
            auto item = target(p + 2, false);
            if (!item || k >= 2) {
                k = 0;
                break;
            }
            imports[k++] = item;
            p += 5;
        }
        if (k != 2 || imports[0] == imports[1])
            continue;
        if (used == 16) {
            used = 0;
            return;
        }
        entries[used++] = {ret, kind, imports[0], imports[1], false};
    }
}
