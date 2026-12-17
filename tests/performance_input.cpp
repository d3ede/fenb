#define FENB_ENGINE_OPTIMIZATIONS
#include "../src/common.hpp"
#include "../src/performance/phase_metrics.hpp"
#include "../src/performance/engine_switch.hpp"
#include <cstdio>
#include <vector>
#include <algorithm>
namespace perfTest {
bool fake = true;
POINT position{310, 280};
HWND captured = nullptr;
int reads = 0, converted = 0, changes = 0;
BOOL WINAPI get(POINT *p) {
    if (!fake)
        return ::GetCursorPos(p);
    if (!p)
        return FALSE;
    *p = position;
    ++reads;
    return TRUE;
}
BOOL WINAPI set(int x, int y) {
    position = {x, y};
    return TRUE;
}
BOOL WINAPI translate(HWND w, POINT *p) {
    if (!fake)
        return ::ScreenToClient(w, p);
    ++converted;
    p->x -= 10;
    p->y -= 22;
    return TRUE;
}
HWND WINAPI getOwner() {
    return captured;
}
HWND WINAPI capture(HWND w) {
    ++changes;
    auto old = captured;
    captured = w;
    return old;
}
}
#define GetCursorPos perfTest::get
#define ScreenToClient perfTest::translate
#define SetCursorPos perfTest::set
#define GetCapture perfTest::getOwner
#define SetCapture perfTest::capture
#include "../src/performance/input_snapshot.hpp"
#undef GetCursorPos
#undef ScreenToClient
#undef SetCursorPos
#undef GetCapture
#undef SetCapture
namespace {
struct Binding {
    void **slot;
    void *original;
    void *ours;
};
bool replaceSlot(Binding) {
    return false;
}
#include "../src/performance/io_timing.inc"
}
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "FAIL line %d\n", __LINE__);                                                \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
int main() {
    using namespace performance::input;
    auto w = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 11, 22, 64, 64,
                             nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    CHECK(w && !IsWindowVisible(w));
    CHECK(scoped(WM_MOUSEMOVE) && scoped(WM_SETCURSOR) && scoped(WM_NCHITTEST) && scoped(WM_INPUT));
    CHECK(!scoped(WM_TIMER) && !scoped(WM_CHAR) && !scoped(WM_KEYDOWN));
    POINT point{};
    {
        drag.held = true;
        Scope s;
        s.enter(w, true);
        for (unsigned i = 0; i < 1000; i++) {
            CHECK(readPosition(&point) && clientPosition(w, &point) && point.x == 300 && point.y == 258);
        }
        CHECK(perfTest::reads == 1 && perfTest::converted == 1);
        CHECK(captureMouse(w) == nullptr && captureMouse(w) == w && perfTest::changes == 1);
        point.x = 71;
        point.y = 91;
        CHECK(clientPosition(w, &point) && point.x == 61 && point.y == 69);
        CHECK(movePosition(200, 100) && readPosition(&point) && clientPosition(w, &point) && point.x == 190 &&
              point.y == 78);
        {
            Scope inner;
            inner.enter(w, false);
            perfTest::position = {42, 24};
            CHECK(readPosition(&point) && clientPosition(w, &point) && point.x == 32 && point.y == 2);
        }
        CHECK(readPosition(&point) && clientPosition(w, &point) && point.x == 32 && point.y == 2);
        CHECK(perfTest::reads == 4 && perfTest::converted == 5);
        CHECK(current == &s.local);
    }
    CHECK(!current && fphase::detail.values[fphase::PositionHits] == 999 &&
          fphase::detail.values[fphase::ConversionHits] == 999);
    CHECK(fphase::detail.values[fphase::CaptureHits] == 1);
    perfTest::fake = false;
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    volatile int sink = 0;
    auto run = [&](bool enabled, int repeat) {
        const auto t = fphase::clock();
        for (int i = 0; i < 1500; i++) {
            Scope s;
            if (enabled)
                s.enter(w, false);
            for (int j = 0; j < repeat; j++) {
                POINT p{};
                if (!readPosition(&p) || !clientPosition(w, &p))
                    return -1.;
                sink = p.x;
            }
        }
        return (fphase::clock() - t) * 1e6 / (1500. * freq.QuadPart);
    };
    for (int count : {1, 8, 32, 128}) {
        std::vector<double> base, next;
        for (int i = 0; i < 8; i++) {
            if (i % 2 == 0) {
                base.push_back(run(false, count));
                next.push_back(run(true, count));
            } else {
                next.push_back(run(true, count));
                base.push_back(run(false, count));
            }
        }
        std::sort(base.begin(), base.end());
        std::sort(next.begin(), next.end());
        CHECK(base[0] > 0 && next[0] > 0);
        printf("%d pairs, median us per dispatch %.3f -> %.3f (%.2fx)\n", count, base[4], next[4],
               base[4] / next[4]);
    }
    DestroyWindow(w);
    {
        fphase::Scope scope(fphase::Receive);
        HANDLE h = cost::openA("missing-file-89dce.cant-exist", GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, 0, nullptr);
        CHECK(h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND);
        wchar_t self[32768];
        const DWORD length = GetModuleFileNameW(nullptr, self, DWORD(std::size(self)));
        CHECK(length && length < std::size(self));
        h = cost::openW(self, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(h != INVALID_HANDLE_VALUE);
        DWORD len = 0;
        BYTE header[2]{};
        CHECK(cost::read(h, header, 2, &len, nullptr) && len == 2 && header[0] == 'M' && header[1] == 'Z');
        CloseHandle(h);
        auto event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        CHECK(cost::wait(event, 0) == WAIT_TIMEOUT && cost::wait(event, 10) == WAIT_TIMEOUT);
        cost::eventFn = WaitForMultipleObjectsEx;
        CHECK(cost::waitEvents(1, &event, FALSE, 0, FALSE) == WAIT_TIMEOUT);
        {
            fphase::Scope scene(fphase::Gather);
            CHECK(cost::waitEvents(1, &event, FALSE, 5, FALSE) == WAIT_TIMEOUT);
            CRITICAL_SECTION mutex;
            InitializeCriticalSection(&mutex);
            cost::enter(&mutex);
            LeaveCriticalSection(&mutex);
            DeleteCriticalSection(&mutex);
        }
        CHECK(fphase::detail.calls[fphase::LockEnter] == 1 && fphase::detail.calls[fphase::EventWait] == 1);
        CHECK(fphase::detail.wait[0] > 0 && fphase::detail.wait[1] > 0 && fphase::detail.io[1] == 0);
        CloseHandle(event);
        CHECK(fphase::detail.calls[fphase::OpenFileCall] == 2 &&
              fphase::detail.values[fphase::BytesRead] == 2);
        CHECK(fphase::detail.calls[fphase::BlockingWait] == 1 && fphase::detail.io[0] > 0);
        performance::engineActive = false;
        CHECK(cost::openA("missing-file-89dce.cant-exist", GENERIC_READ, FILE_SHARE_READ, nullptr,
                          OPEN_EXISTING, 0, nullptr) == INVALID_HANDLE_VALUE);
        CHECK(fphase::detail.calls[fphase::OpenFileCall] == 2);
    }
    puts(
        "PASS hidden window, snapshots, changed point, nested messages, capture, read and wait attribution, last error, disable");
}
