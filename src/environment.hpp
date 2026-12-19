#pragma once
#include "settings.hpp"
#include "client_layout.hpp"
#include <array>

namespace environment_detail {
// Structure fields require the verified Homesickness x86 renderer ABI.
struct Clock {
    double current, begin;
    int fixed, second, minute, hour, day;
    float skyMinutes() const {
        if (hour < 0 || hour > 24 || minute < 0 || minute >= 60 || second < 0 || second >= 60)
            return -1;
        return (hour % 24) * 60 + minute + second / 60.f;
    }
};
struct Timeline {
    double seconds = 43200;
    float selected = -1;
    ULONGLONG tick = 0;
    bool frozen = true;
    double sample(float minutes, bool freeze, ULONGLONG now);
    void reset();
};
using Render = HRESULT(__thiscall *)(void *);
using InitFall = void(__thiscall *)(void *);
struct Binding {
    void *application = nullptr;
    Render *entry = nullptr;
    Render render = nullptr;
    Clock *clock = nullptr;
    unsigned char *sky = nullptr;
    int *weatherOption = nullptr;
    void **player = nullptr;
    InitFall initFall = nullptr;
    DWORD worldId = 0;
    explicit operator bool() const {
        return application && entry && render && clock && sky && weatherOption && player && initFall;
    }
};
struct Precipitation {
    Settings::Weather mode = Settings::Weather::None;
    float intensity = 0;
};
Precipitation CurrentFall(const Binding &, const Settings &);
Binding InspectImage(HMODULE image, const client_detail::Layout &layout = {});
bool PlayerPosition(const Binding &,float (&position)[3],uint64_t *worldKey=nullptr);
// Native fall geometry has a fixed 2000-particle capacity; the supported client uses at most 400.
constexpr size_t ParticleBytes = 2000 * 3 * sizeof(float) * 2;
struct FrameState {
    Timeline time;
    alignas(float) std::array<unsigned char, ParticleBytes> particles{}, savedParticles{};
    Com<IDirect3DTexture9> texture;
    void *player = nullptr;
    int mode = -1, capacity = 0;
    ULONGLONG weatherTick = 0;
    void reset();
};
class FrameScope {
  public:
    FrameScope(const Binding &, FrameState &, const Settings &, ULONGLONG now);
    ~FrameScope();
    Precipitation precipitation(const Settings &, bool ready);
    bool hidingRain() const { return hiddenCount_ && fall_.mode == Settings::Weather::Rain; }
    FrameScope(const FrameScope &) = delete;
    FrameScope &operator=(const FrameScope &) = delete;

  private:
    void restoreWeather();
    Binding b_;
    FrameState &state_;
    std::array<int, 5> clock_{};
    bool time_ = false, weather_ = false;
    Precipitation fall_{};
    int hiddenCount_ = 0;
    int mode_ = 0, count_ = 0, option_ = 0;
    IDirect3DTexture9 *texture_ = nullptr;
};
} // namespace environment_detail

class Environment {
  public:
    ~Environment();
    bool supported();
    void update(const Settings &, bool compare = false);
    void reset();
    float minutes(const Settings &) const;
    float skyMinutes(const Settings &) const;
    environment_detail::Precipitation precipitation(const Settings &, bool ready) const;
    float rainIntensity(const Settings &) const;
    bool playerPosition(float (&position)[3],uint64_t *worldKey=nullptr) const;
};
