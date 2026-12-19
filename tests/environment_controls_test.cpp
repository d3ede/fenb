#include "native_test_abi.hpp"
#include "environment.cpp"
#include <cstdio>

void Log(const char *) {}
namespace {
environment_detail::Clock clockValue{123456, 77, FALSE, 12, 34, 21, 7};
const auto nativeClock = clockValue;
int expectedHour = 21, expectedMinute = 34, calls = 0;
bool rendered = false;
Environment *observer = nullptr;
Settings controls;
environment_detail::Precipitation observed;
int remaining = -1;
float rain = -1;
HRESULT FENB_TEST_THISCALL render(void * FENB_TEST_EDX) {
    ++calls;
    if (observer) {
        observed = observer->precipitation(controls, true);
        remaining = Field<int>(State().binding.sky, Count);
        rain = observer->rainIntensity(controls);
    }
    rendered = clockValue.hour == expectedHour && clockValue.minute == expectedMinute;
    return S_FALSE;
}
void FENB_TEST_THISCALL init(void * FENB_TEST_EDX) {}
}
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %d: %s\n", __LINE__, #x); return 1; } } while (false)
int main() {
    using namespace environment_detail;
    alignas(4) static unsigned char sky[0x2b03c]{};
    int weather = 0, playerObject = 0;
    void *player = &playerObject;
    auto original = std::bit_cast<Render>(&render);
    auto entry = original;
    auto &state = State();
    state.binding = {player, &entry, original, &clockValue, sky, &weather, &player,
                     std::bit_cast<InitFall>(&init)};
    Settings settings;
    settings.timeOverride = settings.freezeTime = true;
    settings.timeMinutes = 90;
    expectedHour = 1; expectedMinute = 30;
    {
        Environment owner;
        for (bool effects : {false, true}) for (bool compare : {false, true}) {
            settings.enabled = effects;
            settings.weatherOverride = true;
            owner.update(settings, compare);
            CHECK(state.installed && entry != original && state.owners.size() == 1);
            CHECK(state.owners.at(&owner).timeOverride);
            CHECK(state.owners.at(&owner).weatherOverride == (effects && !compare));
            // Avoid invoking native precipitation: only inspect its effective request.
            state.owners.at(&owner).weatherOverride = false;
            rendered = false;
            CHECK(entry(player) == S_FALSE && rendered);
            CHECK(!memcmp(&clockValue, &nativeClock, sizeof(clockValue)));
        }
        CHECK(calls == 4);
        settings.enabled = settings.weatherOverride = false;
        settings.timeMinutes = 465;
        expectedHour = 7; expectedMinute = 45;
        owner.update(settings, true);
        rendered = false;
        CHECK(entry(player) == S_FALSE && rendered);
        CHECK(!memcmp(&clockValue, &nativeClock, sizeof(clockValue)));
        settings.timeOverride = false;
        owner.update(settings);
        CHECK(!state.installed && state.owners.empty() && entry == original);
        settings.timeOverride = true;
        owner.update(settings);
        CHECK(state.installed && entry != original);
    }
    CHECK(!state.installed && state.owners.empty() && entry == original);
    CHECK(!memcmp(&clockValue, &nativeClock, sizeof(clockValue)));
    {
        Environment owner;
        observer = &owner;
        controls.weatherFX = true;
        weather = TRUE;
        Field<int>(sky, Count) = 100;
        for (auto type : {Settings::Weather::Rain, Settings::Weather::Snow}) {
            Field<int>(sky, Mode) = type == Settings::Weather::Rain ? 2 : 3;
            controls.weatherRain = type == Settings::Weather::Rain;
            controls.weatherSnow = !controls.weatherRain;
            owner.update(controls);
            CHECK(state.installed && entry(player) == S_FALSE);
            CHECK(observed.mode == type && observed.intensity == .25f && remaining == 0);
            CHECK(Field<int>(sky, Count) == 100 && rain == (controls.weatherRain ? 1.f : 0.f));
            CHECK(owner.precipitation(controls, true).mode == Settings::Weather::None);
            std::swap(controls.weatherRain, controls.weatherSnow);
            owner.update(controls);
            CHECK(entry(player) == S_FALSE && observed.mode == Settings::Weather::None && remaining == 100);
            owner.update(controls, true);
            CHECK(!state.installed && entry == original);
        }
        controls.weatherSnow = controls.weatherRain = false;
        owner.update(controls);
        CHECK(!state.installed && entry == original);
        observer = nullptr;
    }
    state.binding = {};
    puts("PASS: native clock override, effects/comparison independence, live edits, weather policy and hook/state restoration.");
}
