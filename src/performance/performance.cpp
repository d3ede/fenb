#include "performance.hpp"
#include "phase_metrics.hpp"
#include "input_snapshot.hpp"
#include "../render_pose.hpp"
#include <commctrl.h>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include "extra.h"

namespace {
using namespace performance::input;
// Only the host executable's named USER32 imports. Never replace a foreign binding.
struct Binding {
    void **slot = nullptr;
    void *original = nullptr;
    void *ours = nullptr;
};
Binding readSlot, writeSlot, captureSlot, clientSlot, shapeSlot;
bool replaceSlot(const Binding &b, bool undo = false) {
    if (!b.slot || *b.slot != (undo ? b.ours : b.original))
        return false;
    DWORD old, tmp;
    if (!VirtualProtect(b.slot, sizeof(void *), PAGE_READWRITE, &old))
        return false;
    auto expected = undo ? b.ours : b.original;
    auto prior = InterlockedCompareExchangePointer(b.slot, undo ? b.original : b.ours, expected);
    VirtualProtect(b.slot, sizeof(void *), old, &tmp);
    return prior == expected;
}
// Use only the host's public D3DX imports. Leave any existing mod binding alone.
#include "io_timing.inc"
void installMotion() {
    struct CheckScope {
        CheckScope() {
            motion::validating = true;
        }
        ~CheckScope() {
            motion::validating = false;
        }
    } checkScope;
    auto base = reinterpret_cast<BYTE *>(GetModuleHandleW(nullptr));
    if (!base)
        return;
    auto nt =
        reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
    auto dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress)
        return;
    auto d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress);
    for (; d->Name; ++d) {
        auto dll = reinterpret_cast<char *>(base + d->Name);
        if (!d->OriginalFirstThunk || _strnicmp(dll, "d3dx9_", 6) || strlen(dll) != 12 || dll[6] < '0' ||
            dll[6] > '9' || dll[7] < '0' || dll[7] > '9' || _stricmp(dll + 8, ".dll"))
            continue;
        auto module = GetModuleHandleA(dll);
        if (!module)
            continue;
        auto name = reinterpret_cast<IMAGE_THUNK_DATA *>(base + d->OriginalFirstThunk);
        auto slot = reinterpret_cast<void **>(base + d->FirstThunk);
        for (; name->u1.AddressOfData; ++name, ++slot) {
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal))
                continue;
            auto fn = reinterpret_cast<char *>(base + name->u1.AddressOfData + 2);
            if (!strcmp(fn, "D3DXCreateTextureFromFileExA")) {
                cost::texture(slot, module, fn, cost::file, &cost::fromFile);
                continue;
            }
            if (!strcmp(fn, "D3DXCreateTextureFromFileInMemoryEx")) {
                cost::texture(slot, module, fn, cost::memory, &cost::fromMemory);
                continue;
            }
            const bool sl = !strcmp(fn, "D3DXQuaternionSlerp");
            const bool vectorTransform = !strcmp(fn, "D3DXVec3TransformCoord");
            const bool rot = !strcmp(fn, "D3DXMatrixRotationQuaternion");
            const bool mul = !strcmp(fn, "D3DXMatrixMultiply");
            const bool tr = !strcmp(fn, "D3DXMatrixTranspose");
            bool trans = !strcmp(fn, "D3DXMatrixTranslation");
            bool local = !strcmp(fn, "D3DXQuaternionRotationMatrix");
            bool scale = !strcmp(fn, "D3DXMatrixScaling");
            if (!scale && !trans && !local && !sl && !rot && !mul && !tr && !vectorTransform &&
                strcmp(fn, "D3DXMatrixRotationYawPitchRoll"))
                continue;
            auto native = reinterpret_cast<void *>(GetProcAddress(module, fn));
            if (!native || native != *slot)
                continue;
            if (scale) {
                if (!motion::nativeScaling) {
                    motion::nativeScaling = reinterpret_cast<motion::YPR>(native);
                    if (motion::validScaling())
                        replaceSlot({slot, native, reinterpret_cast<void *>(&motion::scaling)});
                }
                continue;
            }
            if (trans) {
                if (!motion::nativeTranslation) {
                    motion::nativeTranslation = reinterpret_cast<motion::YPR>(native);
                    if (motion::validTranslation())
                        replaceSlot({slot, native, reinterpret_cast<void *>(&motion::translation)});
                }
                continue;
            }
            if (local) {
                if (!motion::nativeToQ) {
                    motion::nativeToQ = reinterpret_cast<motion::ToQ>(native);
                    replaceSlot({slot, native, reinterpret_cast<void *>(&motion::toQ)});
                }
                continue;
            }
            if (vectorTransform) {
                if (!motion::nativeVec) {
                    motion::nativeVec = reinterpret_cast<motion::Transform>(native);
                    if (motion::checkVector())
                        replaceSlot({slot, native, reinterpret_cast<void *>(&motion::vec)});
                }
                continue;
            }
            if (rot) {
                if (!motion::nativeRot) {
                    motion::nativeRot = reinterpret_cast<motion::Rot>(native);
                    auto impl = motion::findRotation(motion::nativeRot);
                    if (impl)
                        replaceSlot({slot, native, reinterpret_cast<void *>(impl)});
                }
                continue;
            }
            if (mul || tr) {
                if (mul) {
                    if (motion::nativeMul)
                        continue;
                    motion::nativeMul = reinterpret_cast<motion::Mul>(native);
                } else {
                    if (motion::nativeTr)
                        continue;
                    motion::nativeTr = reinterpret_cast<motion::Tr>(native);
                }
                if (motion::checkMatrices(mul))
                    replaceSlot({slot, native,
                                 mul ? reinterpret_cast<void *>(&motion::multiply)
                                     : reinterpret_cast<void *>(&motion::transpose)});
                continue;
            }
            if (sl && !motion::original) {
                motion::original = reinterpret_cast<motion::SL>(native);
                replaceSlot({slot, native, reinterpret_cast<void *>(&motion::blend)});
            } else if (!sl && !motion::rotate) {
                motion::rotate = reinterpret_cast<motion::YPR>(native);
                replaceSlot({slot, native, reinterpret_cast<void *>(&motion::angles)});
            }
        }
    }
}
bool install() {
    auto user = GetModuleHandleW(L"user32.dll");
    auto base = reinterpret_cast<BYTE *>(GetModuleHandleW(nullptr));
    if (!user || !base)
        return false;
    auto nt =
        reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
    auto dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress)
        return false;
    auto d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress);
    for (; d->Name; ++d) {
        if (!d->OriginalFirstThunk || _stricmp(reinterpret_cast<char *>(base + d->Name), "USER32.dll"))
            continue;
        auto name = reinterpret_cast<IMAGE_THUNK_DATA *>(base + d->OriginalFirstThunk);
        auto slot = reinterpret_cast<void **>(base + d->FirstThunk);
        for (; name->u1.AddressOfData; ++name, ++slot) {
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal))
                continue;
            auto fn = reinterpret_cast<char *>(base + name->u1.AddressOfData + 2);
            Binding *b = nullptr;
            void *ours = nullptr;
            if (!strcmp(fn, "GetCursorPos")) {
                b = &readSlot;
                ours = reinterpret_cast<void *>(&readPosition);
            } else if (!strcmp(fn, "SetCursorPos")) {
                b = &writeSlot;
                ours = reinterpret_cast<void *>(&movePosition);
            } else if (!strcmp(fn, "SetCapture")) {
                b = &captureSlot;
                ours = reinterpret_cast<void *>(&captureMouse);
            } else if (!strcmp(fn, "ScreenToClient")) {
                b = &clientSlot;
                ours = reinterpret_cast<void *>(&clientPosition);
            } else if (!strcmp(fn, "SetCursor")) {
                b = &shapeSlot;
                ours = reinterpret_cast<void *>(&shape);
            } else
                continue;
            if (b->slot)
                return false;
            *b = {slot, reinterpret_cast<void *>(GetProcAddress(user, fn)), ours};
        }
    }
    if (!readSlot.slot || !readSlot.original || *readSlot.slot != readSlot.original)
        return false;
    if (writeSlot.slot && (!writeSlot.original || !replaceSlot(writeSlot)))
        return false;
    if (!replaceSlot(readSlot)) {
        if (writeSlot.slot)
            replaceSlot(writeSlot, true);
        return false;
    }
    // A different mod may already own capture. Keep just the cursor cache then.
    if (!captureSlot.original || !replaceSlot(captureSlot))
        captureSlot = {};
    if (!clientSlot.original || !replaceSlot(clientSlot))
        clientSlot = {};
    if (!shapeSlot.original || !replaceSlot(shapeSlot))
        shapeSlot = {};
    return true;
}
bool bound = false;
bool available() {
    return performance::engineEnabled() && bound && *readSlot.slot == readSlot.ours &&
           (!writeSlot.slot || *writeSlot.slot == writeSlot.ours);
}
volatile LONG initialized;
HWND target, presentation;
bool captureAvailable() {
    return captureSlot.slot && *captureSlot.slot == captureSlot.ours;
}
LRESULT CALLBACK windowProc(HWND w, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    fphase::Scope phase(msg == WM_MOUSEMOVE ? fphase::MouseMove : fphase::Message);
    fphase::add(msg == WM_MOUSEMOVE ? fphase::MouseMoves : fphase::Messages);
    Scope scope;
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(w, windowProc, id);
        target = presentation = nullptr;
        drag = {};
        return DefSubclassProc(w, msg, wp, lp);
    }
    if (msg == WM_KILLFOCUS || msg == WM_CANCELMODE || (msg == WM_ACTIVATEAPP && !wp)) {
        drag.held = false;
    }
    if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK) {
        drag = {};
        drag.held = true;
    }
    if (msg == WM_RBUTTONUP)
        drag.held = false;
    if (scoped(msg) && available()) {
        const bool sameDrag = msg == WM_MOUSEMOVE && drag.held && (wp & MK_RBUTTON) && captureAvailable();
        scope.enter(w, sameDrag);
    }
    if (msg == WM_MOUSEMOVE)
        return DefSubclassProc(w, msg, wp, lp);
    fphase::Part detail(category(msg));
    return DefSubclassProc(w, msg, wp, lp);
}

BOOL CALLBACK findWindow(HWND w, LPARAM param) {
    wchar_t cls[128] = {};
    GetClassNameW(w, cls, 128);
    if (IsWindowVisible(w) && !GetWindow(w, GW_OWNER) && !_wcsicmp(cls, L"D3D Window")) {
        *reinterpret_cast<HWND *>(param) = w;
        return FALSE;
    }
    return TRUE;
}
// Prefer the actual presentation surface selected by FENB. The timer only
// covers the period before the first Present or a destroyed game window.
bool bindInput(HWND w) {
    if (!w || GetWindowThreadProcessId(w, nullptr) != GetCurrentThreadId() || GetAncestor(w, GA_ROOT) != w ||
        GetWindow(w, GW_OWNER))
        return false;
    if (target == w)
        return true;
    if (target && GetWindowThreadProcessId(target, nullptr) != GetCurrentThreadId())
        return false;
    const auto id = reinterpret_cast<UINT_PTR>(&drag);
    if (!SetWindowSubclass(w, windowProc, id, 0))
        return false;
    if (target)
        RemoveWindowSubclass(target, windowProc, id);
    target = w;
    drag = {};
    static bool tried = false;
    if (!tried) {
        tried = true;
        bound = install();
        installMotion();
        cost::installFiles();
    }
    return true;
}
void CALLBACK attach(HWND, UINT, UINT_PTR, DWORD) {
    if (presentation && presentation == target)
        return;
    HWND foreground = GetForegroundWindow();
    if (!target || !IsWindowVisible(target) ||
        (foreground != target && GetWindowThreadProcessId(foreground, nullptr) == GetCurrentThreadId())) {
        HWND w = nullptr;
        EnumThreadWindows(GetCurrentThreadId(), findWindow, reinterpret_cast<LPARAM>(&w));
        if (w)
            bindInput(w);
    }
}
void start() {
    if (InterlockedCompareExchange(&initialized, 1, 0))
        return;
    // The timer and subclass belong to the calling UI thread. Rendering is selected separately.
    HMODULE self;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&start), &self))
        return;
    SetTimer(nullptr, 0, 60, attach);
}
}
#include "chain.h"

namespace performance {
void initializeInput() {
    start();
}
void presentationWindow(HWND w) {
    if (initialized && bindInput(w))
        presentation = w;
}

// Use the same model layout already checked by the FENB hybrid binding.
// This observer has no write access to the model, clock, events or game state.
void observeAnimation(void *model, void *table, void *sampler) noexcept {
    if (!engineEnabled())
        return;
    auto *p = skeleton::parallel::jobs;
    auto &state = skeleton::state;
    if (!p || p->cancelled || !table || !sampler || p->live.coolUntil > state.serial ||
        sampler != skeleton::sampler || !skeleton::parallel::permit || state.rejected || state.cold ||
        state.busy)
        return;
    __try {
        render_pose::Inputs info{};
        if (!render_pose::capture(model, table, info) || info.count < 8 || info.count > 48 ||
            info.frames < 3 || info.next != int(std::bit_cast<float>(info.phase)) + 1)
            return;
        auto *clip = static_cast<skeleton::Clip *>(info.motion);
        auto *prior = info.old ? static_cast<skeleton::Clip *>(info.old) : clip;
        unsigned short cw;
        __asm fnstcw cw
        const skeleton::Key key{clip,
                                prior,
                                info.tracks,
                                info.links,
                                prior->channels,
                                info.output,
                                info.count,
                                info.next,
                                info.anchor,
                                0,
                                std::bit_cast<float>(info.phase),
                                std::bit_cast<float>(info.blend),
                                (unsigned(cw) << 16) | (_mm_getcsr() & 0xffc0u)};
        p->live.add(key, state.serial);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        p->live.coolUntil = state.serial + 180;
    }
}
void wrap(IDirect3D9 **result, AttachView attach) {
    if (!result || !*result)
        return;
    start();
    // The FlyffMod D3D9 entry point is already the renderer contract. Probe
    // native shortcuts independently. Shader source may be external or compiled.
    // The factory tests device capabilities and each upload checks its own FVF.
    static const bool nativeSites = ns9::discover();
    (void)nativeSites;
    if (auto *factory = new (std::nothrow) ns9::Factory(*result, attach)) {
        if (attach(*result, factory, ns9::Factory::destroy))
            *result = factory;
        else
            delete factory;
    }
}
}
