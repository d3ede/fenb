#pragma once
#include <cmath>
#include <cstdint>

namespace sky_cycle {
// Texture-private tags shared by the visible pass and both reflection paths.
enum Layer : unsigned { Day = 3, Clouds, Nebula, Twilight, Night, Special, Moon };
constexpr bool panorama(unsigned tag) {
    return tag == Day || tag == Twilight || tag == Night || tag == Special;
}

// Match the native world clock even when the procedural sky is turned off.
// Clients without a readable clock retain manual local lighting.
inline float lampWeight(float minute) {
    if (!(minute >= 0 && minute <= 1440) || minute <= 340 || minute >= 1190) return 1;
    if (minute >= 420 && minute <= 1080) return 0;
    const float t = minute < 420 ? (420-minute)/80 : (minute-1080)/110;
    return t*t*(3-2*t);
}

struct Key {
    float minute;
    std::uint32_t horizon, upper, shadow, rim;
    float stars, warmth;
};
// Display-space colors, like native DX9 sky art. Dawn and dusk have distinct
// cloud light even when the directional light has exactly the same intensity.
inline constexpr Key midnight{0, 0x303957, 0x101427, 0x1b223b, 0x9eb8ef, 1, 0};
inline constexpr Key keys[] = {
    midnight,
    { 270, 0x394467, 0x151b33, 0x212b49, 0x9cb6eb, 1, 0},
    { 330, 0xea9b90, 0x383e78, 0x694e77, 0xffbaa2, .78f, .52f},
    { 385, 0xffdfb1, 0x6184c4, 0xe9afa4, 0xffefc6, .31f, 1},
    { 465, 0xffedcd, 0x398ae1, 0xc3c5db, 0xfffaf0, 0, .35f},
    { 600, 0x9edeff, 0x167ee3, 0xa2c7ee, 0xffffff, 0, 0},
    { 840, 0x92d6ff, 0x1175dc, 0xaccff4, 0xffffff, 0, 0},
    {1005, 0xffe6bc, 0x357ccd, 0xc4b0ba, 0xfff5d6, 0, .28f},
    {1080, 0xffbc70, 0x696baf, 0xbb5365, 0xffd381, 0, .86f},
    {1135, 0xff9f49, 0x584e91, 0xa93e54, 0xff9947, .08f, 1},
    {1190, 0xce7283, 0x302e63, 0x63375d, 0xf68b80, .55f, .38f},
    {1270, 0x384467, 0x161b30, 0x202841, 0x91abe0, .97f, 0},
    {1440, midnight.horizon, midnight.upper, midnight.shadow, midnight.rim, 1, 0}
};

struct Palette {
    float rows[4][4]{}; // RGB + strength, stars, warmth, panorama type
};
// A tilted orbit keeps the noon disc within reach of the third-person camera.
// The visual sky, shafts and water glints share it without changing scene lighting.
struct SunDirection { float x, y, z; };
inline SunDirection sun(float minute) {
    constexpr float rise = 340, set = 1190;
    if (minute < rise) minute += 1440;
    const float sweep = minute <= set ? (minute - rise) / (set - rise)
                                      : 1 + (minute - set) / (1440 + rise - set);
    const float angle = 3.14159265f * sweep;
    const float s = std::sin(angle), c = std::cos(angle);
    return {.8660254f * s, .5f * s, c};
}
struct MoonLight { float x, y, z, dawn; };
inline MoonLight moon(float minute) {
    const float angle = (minute > 720 ? minute - 1440 : minute) * (6.283185307f / 1440);
    const float s = std::sin(angle), c = std::cos(angle);
    const float dawn = (minute - 389) / 58;
    return {.229f*c + .966f*s, .472f*c, .851f*c - .26f*s, std::exp(-dawn*dawn)};
}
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
