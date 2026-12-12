#pragma once
#include "common.hpp"

// View space, like the native point lights. The client shares particle artwork
// between refinement levels, so use visible energy where no tier is encoded.
struct CharacterLight {
    float position[3]{}, color[3]{}, power = 0;
    unsigned kind = 0;

    static float intensity(float level, float aura) {
        const float t = std::clamp(level / 20.f, 0.f, 1.f);
        const float gain = std::clamp(aura, 0.f, 2.f);
        return .45f * t * (2.f - t) * (1.5f * gain / (1.f + gain));
    }
};
