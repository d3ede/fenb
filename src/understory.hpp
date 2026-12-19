#pragma once
#include "settings.hpp"
#include "packed_texture.hpp"
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>

namespace understory {

struct Species {
    const wchar_t *model, *texture;
    const char *material;
    bool Settings::*enabled;
    float Settings::*frequency;
    float probability, minScale, maxScale;
};

inline constexpr Species SpeciesList[] = {
    {L"Obj_UpresiaGrass01.o3d", L"Obj_UpresiaGrass01.dds", "Obj_UpresiaGrass01.dds",
     &Settings::understoryGrass, &Settings::understoryGrassFrequency, .15f, .81f, 1.20f},
    {L"Obj_UplesiaBush01.o3d", L"Obj_UplesiaBush01.dds", "Obj_UplesiaBush01.dds",
     &Settings::understoryBush, &Settings::understoryBushFrequency, .088f, .84f, 1.20f},
    {L"Obj_UplesiaAniGrass01.o3d", L"Obj_UplesiaAniGrass01.dds", "Obj_UplesiaAniGrass01.dds",
     &Settings::understoryFlowers, &Settings::understoryFlowersFrequency, .056f, .26f, .68f},
};
// One candidate per jittered grid cell, with the observed average count per
// square unit encoded in the acceptance probabilities above.
inline constexpr float Spacing = 2.5f, Distance = 40.f;
// WI_WORLD_KEBARAS (WdKebaras), shown as Azria in the client.
inline constexpr uint32_t AzriaWorldId = 2;
inline constexpr unsigned BushTextureCount = 4; // Narrow leaves, round leaves, blossoms and blue berries.

struct Vertex {
    std::array<float, 3> position, normal;
    std::array<float, 2> uv;
};
static_assert(sizeof(Vertex) == 8*sizeof(float));
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<WORD> indices;
    std::vector<D3DMATRIX> motion;
};

inline std::vector<BYTE> ReadFile(const std::wstring &path, long limit) {
    std::unique_ptr<FILE, decltype(&fclose)> file(_wfopen(path.c_str(), L"rb"), &fclose);
    if (!file || fseek(file.get(), 0, SEEK_END)) return {};
    const long size = ftell(file.get());
    if (size <= 0 || size > limit || fseek(file.get(), 0, SEEK_SET)) return {};
    std::vector<BYTE> bytes(static_cast<size_t>(size));
    if (fread(bytes.data(), 1, bytes.size(), file.get()) != bytes.size()) return {};
    return bytes;
}

class Reader {
    std::span<const BYTE> data_;
    bool valid_ = true;
public:
    explicit Reader(std::span<const BYTE> data) : data_(data) {}
    std::span<const BYTE> take(size_t size) {
        if (size > data_.size()) { valid_ = false; return {}; }
        auto result = data_.first(size);
        data_ = data_.subspan(size);
        return result;
    }
    template<class T> T read() {
        T value{};
        if (auto bytes = take(sizeof(T)); !bytes.empty()) memcpy(&value, bytes.data(), sizeof(T));
        return value;
    }
    unsigned count(unsigned maximum) {
        const unsigned value = read<uint32_t>();
        if (value <= maximum) return value;
        valid_ = false;
        return 0;
    }
    bool complete() const { return valid_ && data_.empty(); }
};

inline bool Rotation(std::array<float, 7> key, D3DMATRIX &matrix) {
    for (float x : key) if (!std::isfinite(x) || std::abs(x) > 32) return false;
    auto [x, y, z, w, px, py, pz] = key;
    const float norm = std::sqrt(x*x + y*y + z*z + w*w);
    if (norm < .99f || norm > 1.01f) return false;
    x /= norm; y /= norm; z /= norm; w /= norm;
    matrix = {};
    matrix._11 = 1 - 2*(y*y + z*z); matrix._12 = 2*(x*y + z*w); matrix._13 = 2*(x*z - y*w);
    matrix._21 = 2*(x*y - z*w); matrix._22 = 1 - 2*(x*x + z*z); matrix._23 = 2*(y*z + x*w);
    matrix._31 = 2*(x*z + y*w); matrix._32 = 2*(y*z - x*w); matrix._33 = 1 - 2*(x*x + y*y);
    matrix._41 = px; matrix._42 = py; matrix._43 = pz; matrix._44 = 1;
    return true;
}

inline bool Transform(Vertex &v, const D3DMATRIX &m) {
    auto apply = [&](std::array<float, 3> &xyz, bool point) {
        const auto [x, y, z] = xyz;
        for (int i = 0; i < 3; ++i) {
            xyz[i] = x*m.m[0][i] + y*m.m[1][i] + z*m.m[2][i] + (point ? m.m[3][i] : 0);
            if (!std::isfinite(xyz[i]) || std::abs(xyz[i]) > 32) return false;
        }
        return true;
    };
    if (!apply(v.position, true) || !apply(v.normal, false)) return false;
    const float length = std::hypot(v.normal[0], v.normal[1], v.normal[2]);
    if (length < .001f) return false;
    for (auto &n : v.normal) n /= length;
    return std::isfinite(v.uv[0]) && std::isfinite(v.uv[1]) &&
           std::abs(v.uv[0]) <= 8 && std::abs(v.uv[1]) <= 8;
}

// The three understory meshes use the O3D 22 rigid layout. The bush has
// one animated parent bone. Only single-material, double-sided cutouts fit.
inline bool ParseMesh(std::span<const BYTE> bytes, const Species &species, Mesh &result) {
    Reader r(bytes);
    r.take(r.read<BYTE>());
    const auto version = r.read<uint32_t>();
    if (version != 22 && !(version == 20 && !strcmp(species.material,"Obj_MaCoPrGr3-01.dds"))) return false;
    r.take(4 + (version == 20 ? 24 : 48) + 24 + 24 + 4); // ID, forces, UV scrolling/reserved, bounds, interpolation
    const unsigned frames = r.count(240), events = r.count(8);
    r.take(events * 12);
    if (r.read<uint32_t>() || r.read<uint32_t>()) return false; // collision mesh and LOD
    Mesh mesh;
    const unsigned bones = r.count(1);
    if (bool(bones) != bool(frames)) return false;
    if (bones) {
        r.take(2 * sizeof(D3DMATRIX)); // base and inverse bind
        r.take(r.count(32));
        r.take(2 * sizeof(D3DMATRIX));
        if (r.read<int32_t>() != -1 || r.read<uint32_t>() != frames || r.read<uint32_t>() != 1) return false;
        mesh.motion.resize(frames);
        for (auto &pose : mesh.motion) if (!Rotation(r.read<std::array<float, 7>>(), pose)) return false;
        r.count(1); // bone transfer flag
    }
    const unsigned pool = r.count(4), parts = r.count(4);
    if (!parts || pool != parts) return false;
    for (unsigned part = 0; part < parts; ++part) {
        if ((r.read<uint32_t>() & 0xffffu) != 0 || r.read<uint32_t>() != 0) return false;
        r.take(4); // object ID
        const auto parent = r.read<int32_t>();
        if (bones ? (parent != 0 || r.read<uint32_t>() != 2) : parent != -1) return false;
        const auto transform = r.read<D3DMATRIX>();
        r.take(24 + 12 + 28); // geometry bounds and flags
        const unsigned positions = r.count(1024), vertices = r.count(1024);
        const unsigned faces = r.count(1024), indices = r.count(3072);
        if (!positions || !vertices || !faces || indices != faces*3) return false;
        r.take(positions * 12);
        const auto base = mesh.vertices.size();
        for (unsigned i = 0; i < vertices; ++i) {
            auto vertex = r.read<Vertex>();
            if (!Transform(vertex, transform)) return false;
            mesh.vertices.push_back(vertex);
        }
        for (unsigned i = 0; i < indices; ++i) {
            const auto index = r.read<WORD>();
            if (index >= vertices) return false;
            mesh.indices.push_back(static_cast<WORD>(base + index));
        }
        r.take(vertices * 2); // position-index remap
        if (r.read<uint32_t>() || r.read<uint32_t>() != 1) return false;
        if (r.read<uint32_t>() > 1) return false; // zero also encodes one material
        r.take(17 * 4); // fixed-function material
        auto material = r.take(r.count(64));
        const auto length = strlen(species.material);
        if (material.size() < length || material.size() > length + 1 ||
            _strnicmp(reinterpret_cast<const char *>(material.data()), species.material, length) ||
            (material.size() > length && material.back() != 0)) return false;
        if (r.read<uint32_t>() != 1 || r.read<uint32_t>() != 0 || r.read<uint32_t>() != faces ||
            r.read<uint32_t>() != 0 || r.read<uint32_t>() != 6 || r.read<uint32_t>() != 255 ||
            r.read<uint32_t>() != 0) return false;
        r.take(28 * 4);
        if (frames && r.read<uint32_t>() != 0) return false; // no separate part animation
    }
    if (!r.complete()) {
        if (r.read<uint32_t>() != frames) return false;
        r.take(frames * 12); // motion attributes
    }
    if (!r.complete()) return false;
    result = std::move(mesh);
    return true;
}

inline bool UploadTexture(IDirect3DDevice9 *device, std::span<const BYTE> bytes,
                          Com<IDirect3DTexture9> &texture) {
    Reader r(bytes);
    if (r.read<uint32_t>() != MAKEFOURCC('D','D','S',' ') || r.read<uint32_t>() != 124) return false;
    r.take(4); // flags
    const unsigned height = r.count(512), width = r.count(512);
    r.take(8);
    const unsigned levels = std::max(1u, r.count(10));
    r.take(44);
    if (r.read<uint32_t>() != 32) return false;
    r.take(4);
    const auto format=D3DFORMAT(r.read<uint32_t>());
    if ((format != D3DFMT_DXT1 && format != D3DFMT_DXT5) || !width || !height ||
        (width & (width-1)) || (height & (height-1))) return false;
    r.take(40);
    if (levels > static_cast<unsigned>(std::bit_width(std::max(width, height)))) return false;

    Com<IDirect3DTexture9> source, target;
    if (FAILED(device->CreateTexture(width,height,levels,0,format,D3DPOOL_SYSTEMMEM,source.out(),nullptr)) ||
        FAILED(device->CreateTexture(width,height,levels,0,format,D3DPOOL_DEFAULT,target.out(),nullptr))) return false;
    for (unsigned level = 0, w = width, h = height; level < levels; ++level) {
        const unsigned pitch = (w+3)/4*(format==D3DFMT_DXT1?8:16), rows = (h+3)/4;
        const auto data = r.take(pitch*rows);
        D3DLOCKED_RECT lock{};
        if (data.empty() || FAILED(source->LockRect(level, &lock, nullptr, 0))) return false;
        for (unsigned y = 0; y < rows; ++y)
            memcpy(static_cast<BYTE *>(lock.pBits) + y*lock.Pitch, data.data() + y*pitch, pitch);
        if (FAILED(source->UnlockRect(level))) return false;
        w = std::max(1u, w/2);
        h = std::max(1u, h/2);
    }
    if (!r.complete() || FAILED(device->UpdateTexture(source, target))) return false;
    std::swap(texture.p, target.p);
    return true;
}

inline bool UploadTexture(IDirect3DDevice9 *device, const PackedTexture &art,
                          Com<IDirect3DTexture9> &texture) {
    const auto bytes = art.unpack();
    return bytes && UploadTexture(device, std::span<const BYTE>(bytes.get(), art.size), texture);
}

}
