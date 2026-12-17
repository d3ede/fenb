#pragma once
#include "phase_metrics.hpp"
namespace performance::input {
struct Drag {
    bool held = false;
};
inline thread_local Drag drag;
struct Snapshot {
    bool valid = false, converted = false;
    POINT point{}, client{};
    HWND window = nullptr, owner = nullptr;
    unsigned revision = 0;
    void invalidate() {
        valid = converted = false;
        ++revision;
    }
};
inline constinit thread_local Snapshot *current = nullptr;
struct Scope {
    Snapshot local;
    Snapshot *previous = current;
    Scope() {
        current = nullptr;
    }
    void enter(HWND window, bool capture) {
        local.window = window;
        local.owner = capture ? window : nullptr;
        current = &local;
    }
    Scope(const Scope &) = delete;
    ~Scope() {
        current = previous;
        if (previous) {
            previous->invalidate();
            if (!drag.held)
                previous->owner = nullptr;
        }
    }
};
inline fphase::Detail category(UINT msg) {
    switch (msg) {
    case WM_NCHITTEST:
        return fphase::HitTestMsg;
    case WM_SETCURSOR:
        return fphase::SetCursorMsg;
    case WM_INPUT:
        return fphase::RawMsg;
    case WM_CAPTURECHANGED:
        return fphase::CaptureMsg;
    case WM_TIMER:
        return fphase::TimerMsg;
    case WM_NCMOUSEMOVE:
        return fphase::NonClientMoveMsg;
    default:
        return fphase::OtherMsg;
    }
}
inline bool scoped(UINT msg) {
    return msg == WM_MOUSEMOVE || msg == WM_NCHITTEST || msg == WM_SETCURSOR || msg == WM_INPUT ||
           msg == WM_NCMOUSEMOVE || msg == WM_CAPTURECHANGED;
}
// One lazy sample of the actual cursor per synchronous dispatch. WM_INPUT
// itself, key/button transitions and the native message result stay untouched.
inline BOOL WINAPI readPosition(LPPOINT p) {
    auto s = current;
    if (!p || !s)
        return GetCursorPos(p);
    if (s->valid) {
        ++fphase::detail.values[fphase::PositionHits];
        *p = s->point;
        return TRUE;
    }
    const auto rev = s->revision;
    fphase::Part part(fphase::CursorRead);
    if (!GetCursorPos(p))
        return FALSE;
    if (rev == s->revision) {
        s->point = *p;
        s->valid = true;
    }
    return TRUE;
}
inline BOOL WINAPI clientPosition(HWND w, LPPOINT p) {
    auto s = current;
    // Do not cache arbitrary conversions, other windows, or points from
    // LPARAM. Only a conversion of this exact cursor sample is eligible.
    if (!s || !p || !s->valid || s->window != w || s->point.x != p->x || s->point.y != p->y)
        return ScreenToClient(w, p);
    if (s->converted) {
        ++fphase::detail.values[fphase::ConversionHits];
        *p = s->client;
        return TRUE;
    }
    const auto rev = s->revision;
    fphase::Part part(fphase::ClientPoint);
    if (!ScreenToClient(w, p))
        return FALSE;
    if (rev == s->revision) {
        s->client = *p;
        s->converted = true;
    }
    return TRUE;
}
inline BOOL WINAPI movePosition(int x, int y) {
    if (!current)
        return SetCursorPos(x, y);
    current->invalidate();
    fphase::Part part(fphase::CursorMove);
    return SetCursorPos(x, y);
}
inline HWND WINAPI captureMouse(HWND w) {
    auto s = current;
    if (!s)
        return SetCapture(w);
    if (s->owner && s->owner == w && GetCapture() == w) {
        ++fphase::detail.values[fphase::CaptureHits];
        return w;
    }
    fphase::Part part(fphase::Capture);
    return SetCapture(w);
}
inline HCURSOR WINAPI shape(HCURSOR cursor) {
    if (!current)
        return SetCursor(cursor);
    fphase::Part part(fphase::CursorShape);
    return SetCursor(cursor);
}
}
