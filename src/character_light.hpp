#pragma once
#include "common.hpp"
#include <array>

// View space, like the native point lights. The client shares particle artwork
// between refinement levels, so use visible energy where no tier is encoded.
struct CharacterLight {
    float position[3]{}, color[3]{}, power = 0;
    unsigned kind = 0;
    bool elemental = false;

    static float intensity(float level, float aura) {
        const float t = std::clamp(level / 20.f, 0.f, 1.f);
        const float gain = std::clamp(aura, 0.f, 2.f);
        return .45f * t * (2.f - t) * (1.5f * gain / (1.f + gain));
    }
};

// Draws are in view space. Only world positions survive between frames so
// moving the camera cannot drag a fading source along with the viewport.
class CharacterLightFilter {
    struct Track {
        CharacterLight world;
        ULONGLONG seen = 0;
    };
    std::array<Track,8> history_{};
    std::array<unsigned,8> samples_{};

    static float separation(const CharacterLight &a, const CharacterLight &b) {
        float squared = 0;
        for (int i=0; i<3; ++i) {
            const float delta = a.position[i]-b.position[i];
            squared += delta*delta;
        }
        return squared;
    }
    static float cost(const CharacterLight &light) {
        const auto &p = light.position;
        // A nearby actor at the edge should not evict both central glows
        // simply because its camera-space Z is smaller.
        return 4*(p[0]*p[0]+p[1]*p[1])+p[2]*p[2];
    }
  public:
    std::array<CharacterLight,8> lights{};
    unsigned count = 0;
    void beginFrame() { count = 0; }
    void clear() { count = 0; history_ = {}; }
    void add(const CharacterLight &light) {
        if (!(light.power>0) || !(light.position[2]>0) || !std::isfinite(cost(light))) return;
        unsigned slot = count;
        float worst = cost(light);
        for (unsigned i=0; i<count; ++i) {
            auto &item = lights[i];
            if (item.kind==light.kind && separation(item,light)<=2.25f) {
                // A neutral refinement layer can overlap a visible element.
                // Keep one weapon light and prefer the element in either draw order.
                if (item.elemental != light.elemental) {
                    if (light.elemental) { item=light; samples_[i]=1; }
                    return;
                }
                // Multiple layers represent one emission. Average equal
                // peaks rather than following whichever particle drew first.
                if (light.power>item.power) { item=light; samples_[i]=1; }
                else if (light.power==item.power) {
                    const float weight = 1.f / ++samples_[i];
                    for (int k=0; k<3; ++k)
                        item.position[k] += (light.position[k]-item.position[k])*weight;
                }
                return;
            }
            if (count==lights.size() && cost(item)>worst) { worst=cost(item); slot=i; }
        }
        if (slot==lights.size()) return;
        if (slot==count) ++count;
        lights[slot]=light;
        samples_[slot]=1;
    }
    void resolve(const D3DMATRIX &view, const float *eye, ULONGLONG now) {
        constexpr ULONGLONG hold=55, lifetime=170;
        std::array<Track,8> next{};
        for (unsigned i=0; i<count; ++i) {
            auto &track = next[i];
            track = {lights[i],now};
            auto &world = track.world;
            for (int k=0; k<3; ++k) {
                world.position[k]=eye[k];
                for (int j=0; j<3; ++j) world.position[k]+=lights[i].position[j]*view.m[k][j];
            }
            Track *match=nullptr;
            float best=2.25f;
            for (auto &old:history_) {
                if (!old.world.power || old.world.kind!=world.kind || now-old.seen>=lifetime) continue;
                const float d=separation(world,old.world);
                if (d<best) { best=d; match=&old; }
            }
            if (!match) continue;
            const float dt=float(now-match->seen);
            // A short time constant damps particle jitter. Cap the spatial
            // lag even when sprinting or recovering from a dropped frame.
            const float lag=std::min(std::exp(-dt/38.f),.1f/std::sqrt(std::max(best,.0001f)));
            for (int k=0; k<3; ++k)
                world.position[k]+=(match->world.position[k]-world.position[k])*lag;
            world.power+=(match->world.power-world.power)*std::exp(-dt/65.f);
            match->world.power=0;
        }
        const unsigned observed=count;
        for (const auto &old:history_) {
            if (count==next.size()) break;
            if (old.world.power>0 && now-old.seen<lifetime) next[count++]=old;
        }
        history_=next;
        for (unsigned i=0; i<count; ++i) {
            auto &out=lights[i];
            out=next[i].world;
            for (int j=0; j<3; ++j) {
                out.position[j]=0;
                for (int k=0; k<3; ++k)
                    out.position[j]+=(next[i].world.position[k]-eye[k])*view.m[k][j];
            }
            if (i>=observed)
                out.power*=std::min(1.f,float(lifetime-(now-next[i].seen))/(lifetime-hold));
        }
    }
};
