#pragma once
#include <cstdint>
#include <memory>

// Each stream contains exactly one original mip chain (including the DDS
// header when required by the uploader). Only the upload needs a CPU copy.
struct PackedTexture {
    const std::uint64_t *data;
    unsigned packedSize, size;

    [[nodiscard]] std::unique_ptr<unsigned char[]> unpack() const noexcept;
};
