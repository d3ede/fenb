#pragma once
#include <windows.h>
#include <d3d9.h>
#include <algorithm>
#include <array>
#include <bit>
#include <vector>
#include <unordered_map>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <type_traits>

// Local x86 D3D9 scene stream. No native pointers, process data or UI commands.
namespace tape {
constexpr DWORD magic = 0x31504646, version = 1, limit = 320u << 20;
struct Header {
    DWORD signature=magic, format=version, width=0, height=0, frames=0, draws=0;
    DWORD assets=0, missing=0, skipped=0, bounded=0, bytes=0;
};
enum Op : DWORD { Frame=1, End, Clear, Mesh, Patch, Texture, Level, Vertex, Pixel, Layout,
    Render, Stage, Sampler, Transform, Material, Light, Lit, Viewport, Scissor, Plane,
    VS, PS, VF, VI, VB, PF, PI, PB, Fvf, Decl, Stream, Index, Bind,
    Draw, Indexed, Immediate, ImmediateIndexed, Model, Bones };
// No host pointers, padding, floating-point environment or arbitrary memory.
struct Joint { int parent; DWORD animated; float values[16]; };
inline DWORD poseHash(const void *src,unsigned bytes){
    auto *p=static_cast<const unsigned char*>(src);
    DWORD result=2166136261u;
    for(unsigned i=0;i<bytes;++i)result=(result^p[i])*16777619u;
    return result;
}
struct Packet { Op op; DWORD size=0, a=0,b=0,c=0,d=0,e=0,f=0; };
constexpr DWORD align4(DWORD n){return (n+3u)&~3u;}
inline DWORD vertices(DWORD type, DWORD n) {
    switch(type){
        case D3DPT_POINTLIST:return n;
        case D3DPT_LINELIST:return n*2;
        case D3DPT_LINESTRIP:return n+1;
        case D3DPT_TRIANGLELIST:return n*3;
        case D3DPT_TRIANGLESTRIP:case D3DPT_TRIANGLEFAN:return n+2;
        default:return 0;
    }
}
inline bool pitch(DWORD fmt, DWORD w, DWORD h, DWORD& row, DWORD& rows) {
    if(!w||!h||w>16384||h>16384)return false;
    rows=h;
    switch(fmt){
    case D3DFMT_DXT1:case D3DFMT_DXT2:case D3DFMT_DXT3:case D3DFMT_DXT4:case D3DFMT_DXT5:
        row=((w+3)/4)*(fmt==D3DFMT_DXT1?8:16);rows=(h+3)/4;return true;
    case D3DFMT_A8:case D3DFMT_L8:case D3DFMT_A4L4:row=w;return true;
    case D3DFMT_A4R4G4B4:case D3DFMT_A1R5G5B5:case D3DFMT_R5G6B5:case D3DFMT_X1R5G5B5:
    case D3DFMT_X4R4G4B4:case D3DFMT_A8L8:case D3DFMT_V8U8:case D3DFMT_L16:case D3DFMT_R16F:row=w*2;return true;
    case D3DFMT_R8G8B8:row=w*3;return true;
    case D3DFMT_A8R8G8B8:case D3DFMT_X8R8G8B8:case D3DFMT_A8B8G8R8:case D3DFMT_X8B8G8R8:
    case D3DFMT_G16R16:case D3DFMT_G16R16F:case D3DFMT_R32F:case D3DFMT_A2R10G10B10:row=w*4;return true;
    case D3DFMT_A16B16G16R16F:case D3DFMT_A16B16G16R16:case D3DFMT_G32R32F:row=w*8;return true;
    case D3DFMT_A32B32G32R32F:row=w*16;return true;
    default:return false;
    }
}
}
