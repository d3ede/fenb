#include "native_test_abi.hpp"
#include "environment.cpp"
#include <cstdio>

void Log(const char *) {}
namespace {
environment_detail::Clock clockValue{123456, 77, FALSE, 12, 34, 21, 7};
const auto nativeClock = clockValue;
int expectedHour = 21, expectedMinute = 34, calls = 0;
bool rendered = false;
HRESULT FENB_TEST_THISCALL render(void * FENB_TEST_EDX) {
    ++calls;
    rendered = clockValue.hour == expectedHour && clockValue.minute == expectedMinute;
    return S_FALSE;
}
void FENB_TEST_THISCALL init(void * FENB_TEST_EDX) {}
}
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %d: %s\n", __LINE__, #x); return 1; } } while (false)
int main() {
    using namespace environment_detail;
    unsigned char sky = 0;
    int weather = 0, playerObject = 0;
    void *player = &playerObject;
    auto original = std::bit_cast<Render>(&render);
    auto entry = original;
    auto &state = State();
    state.binding = {player, &entry, original, &clockValue, &sky, &weather, &player,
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
    state.binding = {};
    puts("PASS: native clock override, effects/comparison independence, live edits, weather policy and hook/state restoration.");
}
