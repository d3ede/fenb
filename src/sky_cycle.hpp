#pragma once
#include <cmath>
#include <cstdint>

namespace sky_cycle {
// Texture-private tags shared by the visible pass and both reflection paths.
enum Layer : unsigned { Day = 3, Clouds, Nebula, Twilight, Night, Special };
constexpr bool panorama(unsigned tag) {
    return tag == Day || tag == Twilight || tag == Night || tag == Special;
}

struct Key {
    float minute;
    std::uint32_t horizon, upper, shadow, rim;
    float stars, warmth;
};
// Display-space colors, like native DX9 sky art. Dawn and dusk have distinct
// cloud light even when the directional light has exactly the same intensity.
inline constexpr Key midnight{0, 0x364267, 0x14182b, 0x212740, 0x8297d2, 1, 0};
inline constexpr Key keys[] = {
    midnight,
    { 270, 0x45517a, 0x191f3b, 0x2a3050, 0x94a2d9, 1, 0},
    { 330, 0xea9b90, 0x383e78, 0x694e77, 0xffbaa2, .78f, .52f},
    { 385, 0xffdba8, 0x5577b9, 0xd89591, 0xfff1c7, .31f, 1},
    { 465, 0xffedcd, 0x398ae1, 0xc3c5db, 0xfffaf0, 0, .35f},
    { 600, 0x9edeff, 0x167ee3, 0xa2c7ee, 0xffffff, 0, 0},
    { 840, 0x92d6ff, 0x1175dc, 0xaccff4, 0xffffff, 0, 0},
    {1005, 0xffe6bc, 0x357ccd, 0xc4b0ba, 0xfff5d6, 0, .28f},
    {1080, 0xffbc70, 0x696baf, 0xbb5365, 0xffd381, 0, .86f},
    {1135, 0xff9f49, 0x584e91, 0xa93e54, 0xff9947, .08f, 1},
    {1190, 0xce7283, 0x302e63, 0x63375d, 0xf68b80, .55f, .38f},
    {1270, 0x414d78, 0x191e39, 0x272d4c, 0x879bd8, .97f, 0},
    {1440, midnight.horizon, midnight.upper, midnight.shadow, midnight.rim, 1, 0}
};

struct Palette {
    float rows[4][4]{}; // RGB + strength, stars, warmth, panorama type
};
inline Palette sample(float minute, float strength) {
    Palette palette;
    if (!(minute >= 0 && minute <= 1440 && strength > 0))
        return palette;
    unsigned i = 1;
    while (keys[i].minute < minute)
        ++i;
    const auto &a = keys[i - 1], &b = keys[i];
    float t = (minute - a.minute) / (b.minute - a.minute);
    t = t * t * (3 - 2 * t);
    auto mix = [t](float x, float y) { return x + (y - x) * t; };
    auto rgb = [&](int row, unsigned x, unsigned y) {
        for (int c = 0; c < 3; ++c) {
            int shift = 16 - 8 * c;
            palette.rows[row][c] = mix((x >> shift) & 255, (y >> shift) & 255) / 255.f;
        }
    };
    rgb(0, a.horizon, b.horizon);
    rgb(1, a.upper, b.upper);
    rgb(2, a.shadow, b.shadow);
    rgb(3, a.rim, b.rim);
    palette.rows[0][3] = 1 - std::pow(1 - strength, 3.f);
    palette.rows[1][3] = mix(a.stars, b.stars);
    palette.rows[2][3] = mix(a.warmth, b.warmth);
    return palette;
}
} // namespace sky_cycle
