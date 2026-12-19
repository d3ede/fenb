#pragma once
#include "settings.hpp"

class Optimization {
#ifdef FENB_FRAME_PROFILE
    bool profiling=true;
#endif
  public:
    ~Optimization();
    bool supported();
    bool effectsSupported();
    bool animationSupported();
    void finishAnimations();
    void setWindWorld(uint64_t worldKey);
    bool petEffectsSupported();
    bool actorVisibilitySupported();
    float actorDistanceMaximum();
    void update(const Settings &, bool forceAnimation = false);
};
