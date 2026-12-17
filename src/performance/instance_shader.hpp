#pragma once
#include "submission_stats.hpp"
#include <array>
#include <cstring>

namespace performance {
// Translate straight-line D3D9 vertex programs. The original arithmetic, outputs,
// texture reads and pixel shader are untouched. Only constant addressing changes:
// stream 1 provides exact integer bases for bone and per-object float registers.
// Unknown instructions, dynamic control flow, ambiguous declarations and arbitrary
// indexing are rejected. No program address, filename or shader hash is involved.
struct InstanceShader {
    using VS = IDirect3DVertexShader9;
    using Decl = IDirect3DVertexDeclaration9;
    VS *source = nullptr, *program = nullptr;
    Decl *layout = nullptr, *expanded = nullptr;
    unsigned first = 96, limit = 0;
    bool bones = false;
    void clear() {
        Drop(expanded);
        Drop(program);
        Drop(source);
        Drop(layout);
        first = 96;
        limit = 0;
        bones = false;
    }
    static unsigned regType(DWORD v) {
        return ((v >> 28) & 7) | ((v >> 8) & 24);
    }
    static unsigned arity(unsigned op) {
        switch (op) {
        case D3DSIO_MOV:
        case D3DSIO_RCP:
        case D3DSIO_RSQ:
        case D3DSIO_EXP:
        case D3DSIO_LOG:
        case D3DSIO_LIT:
        case D3DSIO_FRC:
        case D3DSIO_ABS:
        case D3DSIO_NRM:
            return 2;
        case D3DSIO_MAD:
        case D3DSIO_LRP:
            return 4;
        case D3DSIO_DCL:
            return 2;
        case D3DSIO_MUL:
        case D3DSIO_ADD:
        case D3DSIO_SUB:
        case D3DSIO_DP3:
        case D3DSIO_DP4:
        case D3DSIO_MIN:
        case D3DSIO_MAX:
        case D3DSIO_SLT:
        case D3DSIO_SGE:
        case D3DSIO_M4x4:
        case D3DSIO_M4x3:
        case D3DSIO_M3x4:
        case D3DSIO_M3x3:
        case D3DSIO_M3x2:
        case D3DSIO_DST:
        case D3DSIO_POW:
        case D3DSIO_CRS:
            return 3;
        default:
            return 0;
        }
    }
    static unsigned rows(unsigned op) {
        if (op == D3DSIO_M4x4 || op == D3DSIO_M3x4)
            return 4;
        if (op == D3DSIO_M4x3 || op == D3DSIO_M3x3)
            return 3;
        return op == D3DSIO_M3x2 ? 2 : 1;
    }
    bool build(IDirect3DDevice9 *dev) {
        D3DVERTEXELEMENT9 elements[MAXD3DDECLLENGTH + 2]{};
        UINT count = MAXD3DDECLLENGTH + 1;
        if (!source || !layout || FAILED(layout->GetDeclaration(elements, &count)) || count < 2 ||
            count > MAXD3DDECLLENGTH || elements[count - 1].Stream != 0xff)
            return false;
        int blend = -1;
        for (unsigned j = 0; j + 1 < count; ++j) {
            auto &e = elements[j];
            if (e.Stream || e.Method != D3DDECLMETHOD_DEFAULT ||
                (e.Usage == D3DDECLUSAGE_TEXCOORD && e.UsageIndex == 7))
                return false;
            if (e.Usage == D3DDECLUSAGE_BLENDINDICES && !e.UsageIndex && e.Type == D3DDECLTYPE_SHORT2 &&
                e.Offset == 20)
                blend = int(j);
        }
        DWORD code[1024], out[2048];
        UINT bytes = sizeof(code);
        if (FAILED(source->GetFunction(nullptr, &bytes)) || bytes > sizeof code || bytes < 12 || bytes % 4 ||
            FAILED(source->GetFunction(code, &bytes)))
            return false;
        const bool legacy = code[0] == D3DVS_VERSION(1, 1);
        if (!legacy && code[0] != D3DVS_VERSION(2, 0) && code[0] != D3DVS_VERSION(3, 0))
            return false;
        unsigned length = bytes / 4, inputs = 0;
        int indexReg = -1;
        constexpr DWORD relative = D3DSHADER_ADDRMODE_RELATIVE;
        for (unsigned pass = 0; pass < 2; pass++) {
            unsigned pos = 1, dst = 1, lane = 0;
            out[0] = legacy ? D3DVS_VERSION(2, 0) : code[0];
            bool begun = false, relativeLoaded = false, directLoaded = false;
            if (pass) {
                if (!inputs || first >= limit || limit > 96)
                    return false;
                for (; lane < 16 && (inputs & (1u << lane)); lane++) {
                }
                if (lane == 16)
                    return false;
            }
            while (pos < length) {
                DWORD token = code[pos++], op = token & 0xffff;
                if (token == D3DSIO_END)
                    break;
                if (op == D3DSIO_COMMENT) {
                    unsigned skip = (token >> 16) & 0x7fff;
                    if (skip > length - pos)
                        return false;
                    pos += skip;
                    continue;
                }
                const unsigned n = arity(op);
                if (!n || n >= length - pos || dst + 32 >= std::size(out) || (token & 0xf0ff0000u) ||
                    (!legacy && ((token >> 24) & 15) != n))
                    return false;
                const auto *arg = code + pos;
                pos += n;
                if (op == D3DSIO_DCL) {
                    if (begun)
                        return false;
                    if (regType(arg[1]) == D3DSPR_INPUT) {
                        unsigned reg = arg[1] & 2047;
                        if (reg >= 16 || (arg[0] & 0xf000f) == 0x70005)
                            return false;
                        inputs |= 1u << reg;
                        if ((arg[0] & 0xf000f) == D3DDECLUSAGE_BLENDINDICES)
                            indexReg = int(reg);
                    }
                    out[dst++] = 0x0200001f;
                    out[dst++] = arg[0];
                    out[dst++] = arg[1];
                    continue;
                }
                if (!begun) {
                    begun = true;
                    out[dst++] = 0x0200001f;
                    out[dst++] = 0x80070005;
                    out[dst++] = 0x900f0000 | lane;
                    if (pass && bones) {
                        out[dst++] = 0x02000001;
                        out[dst++] = 0x8003000a;
                        out[dst++] = 0x90e40000 | lane;
                    }
                }
                for (unsigned j = 0; j < n; j++) {
                    auto type = regType(arg[j]);
                    auto reg = arg[j] & 2047;
                    if (!(arg[j] & 0x80000000) || (type == D3DSPR_TEMP && reg >= 10) ||
                        (type == D3DSPR_INPUT && (reg >= 16 || !(inputs & (1u << reg)))) ||
                        (j && type == D3DSPR_ADDR))
                        return false;
                }
                if (regType(arg[0]) == D3DSPR_ADDR) {
                    if (!legacy || op != D3DSIO_MOV || arg[0] != 0xb0010000 || indexReg < 0 || blend < 0 ||
                        (arg[1] != (0x90000000u | indexReg) && arg[1] != (0x90550000u | indexReg)))
                        return false;
                    bones = true;
                    relativeLoaded = true;
                    directLoaded = false;
                    // a0.x = integral SHORT2 index + integral palette base.
                    out[dst++] = 0x03000002;
                    out[dst++] = 0x8001000b;
                    out[dst++] = 0x8000000a;
                    out[dst++] = arg[1];
                    out[dst++] = 0x02000000 | D3DSIO_MOVA;
                    out[dst++] = 0xb0010000;
                    out[dst++] = 0x8000000b;
                    continue;
                }
                bool direct = false, indirect = false;
                for (unsigned j = 1; j < n; j++) {
                    if (regType(arg[j]) != D3DSPR_CONST) {
                        if (arg[j] & relative)
                            return false;
                        continue;
                    }
                    unsigned slot = arg[j] & 2047;
                    if (arg[j] & relative) {
                        if (!legacy || !relativeLoaded || slot || j != n - 1 || rows(op) != 3)
                            return false;
                        indirect = true;
                    } else {
                        direct = true;
                        first = std::min(first, slot);
                        limit = std::max(limit, slot + (j == n - 1 ? rows(op) : 1));
                    }
                }
                if (direct && indirect)
                    return false;
                if (direct && !directLoaded) {
                    out[dst++] = 0x02000000 | D3DSIO_MOVA;
                    out[dst++] = 0xb0010000;
                    out[dst++] = bones ? 0x8055000a : (0x90550000 | lane);
                    directLoaded = true;
                    relativeLoaded = false;
                }
                auto at = dst++;
                out[dst++] = arg[0];
                for (unsigned j = 1; j < n; j++) {
                    auto src = arg[j];
                    if (regType(src) != D3DSPR_CONST) {
                        out[dst++] = src;
                        continue;
                    }
                    if (!(src & relative))
                        src = (src - first) | relative;
                    out[dst++] = src;
                    out[dst++] = 0xb0000000;
                }
                out[at] = op | ((dst - at - 1) << 24);
            }
            if (pos != length || code[pos - 1] != D3DSIO_END || !begun)
                return false;
            if (pass) {
                out[dst] = D3DSIO_END;
                elements[count] = elements[count - 1];
                elements[count - 1] = {1, 0, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD,
                                       7};
                if (FAILED(dev->CreateVertexDeclaration(elements, &expanded)))
                    return false;
                if (FAILED(dev->CreateVertexShader(out, &program))) {
                    Drop(expanded);
                    return false;
                }
            }
        }
        return true;
    }
};
}
