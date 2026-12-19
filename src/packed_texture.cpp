#include "packed_texture.hpp"
#include <bit>
#include <new>

// Compile only the standalone inflater, without a zlib DLL or archive support.
#define MINIZ_NO_STDIO
#define MINIZ_NO_TIME
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_APIS
#include "../vendor/miniz-3.1.0/miniz_tinfl.c"

std::unique_ptr<unsigned char[]> PackedTexture::unpack() const noexcept {
    static_assert(std::endian::native == std::endian::little);
    std::unique_ptr<unsigned char[]> bytes(new (std::nothrow) unsigned char[size]);
    if (!bytes || tinfl_decompress_mem_to_mem(bytes.get(), size, data, packedSize,
                                              TINFL_FLAG_PARSE_ZLIB_HEADER) != size)
        return {};
    return bytes;
}
