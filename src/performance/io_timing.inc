// Called only through unmodified imports belonging to the game. This code
// never retains handles, filenames, buffer contents or requests. File and
// synchronization calls execute exactly once, with the original arguments.
namespace cost {
inline bool measuring() {
    if (!performance::engineEnabled() || !fphase::timer.mark)
        return false;
    switch (fphase::timer.active) {
    case fphase::Gather:
    case fphase::Receive:
    case fphase::Mover:
    case fphase::World:
    case fphase::Legacy:
    case fphase::FrameMove:
    case fphase::Animation:
    case fphase::Followers:
    case fphase::Scene:
    case fphase::Effects:
        return true;
    default:
        return false;
    }
}
template <class F> auto observe(fphase::Detail kind, F call) {
    if (!measuring())
        return call();
    const DWORD old = GetLastError();
    DWORD error;
    decltype(call()) result;
    {
        fphase::Part timing(kind);
        SetLastError(old);
        result = call();
        error = GetLastError();
    }
    SetLastError(error);
    return result;
}
HANDLE WINAPI openA(LPCSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD creation,
                    DWORD flags, HANDLE tmpl) {
    return observe(fphase::OpenFileCall,
                   [&] { return CreateFileA(path, access, share, sa, creation, flags, tmpl); });
}
HANDLE WINAPI openW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD creation,
                    DWORD flags, HANDLE tmpl) {
    return observe(fphase::OpenFileCall,
                   [&] { return CreateFileW(path, access, share, sa, creation, flags, tmpl); });
}
BOOL WINAPI read(HANDLE f, LPVOID dst, DWORD size, LPDWORD actual, LPOVERLAPPED ov) {
    if (ov || !measuring())
        return ReadFile(f, dst, size, actual, ov);
    auto ok = observe(fphase::ReadFileCall, [&] { return ReadFile(f, dst, size, actual, ov); });
    if (ok && actual)
        fphase::detail.values[fphase::BytesRead] += *actual;
    return ok;
}
DWORD WINAPI wait(HANDLE h, DWORD ms) {
    if (!ms)
        return WaitForSingleObject(h, ms);
    return observe(fphase::BlockingWait, [&] { return WaitForSingleObject(h, ms); });
}
DWORD WINAPI waitEx(HANDLE h, DWORD ms, BOOL alertable) {
    if (!ms || alertable)
        return WaitForSingleObjectEx(h, ms, alertable);
    return observe(fphase::BlockingWait, [&] { return WaitForSingleObjectEx(h, ms, alertable); });
}
DWORD WINAPI waitMany(DWORD n, const HANDLE *h, BOOL all, DWORD ms) {
    if (!ms)
        return WaitForMultipleObjects(n, h, all, ms);
    return observe(fphase::BlockingWait, [&] { return WaitForMultipleObjects(n, h, all, ms); });
}
// Timing only. Never inspect a lock or change its contention policy.
void WINAPI enter(LPCRITICAL_SECTION lock) {
    const auto phase = fphase::timer.active;
    if ((phase != fphase::Receive && phase != fphase::Gather && phase != fphase::Mover) || !measuring()) {
        EnterCriticalSection(lock);
        return;
    }
    const DWORD old = GetLastError();
    DWORD error;
    {
        fphase::Part timing(fphase::LockEnter);
        SetLastError(old);
        EnterCriticalSection(lock);
        error = GetLastError();
    }
    SetLastError(error);
}
using EventFn = DWORD(WINAPI *)(DWORD, const HANDLE *, BOOL, DWORD, BOOL);
EventFn eventFn = nullptr;
DWORD WINAPI waitEvents(DWORD n, const HANDLE *h, BOOL all, DWORD ms, BOOL alertable) {
    if (!ms || alertable)
        return eventFn(n, h, all, ms, alertable);
    return observe(fphase::EventWait, [&] { return eventFn(n, h, all, ms, alertable); });
}
void installFiles() {
    auto base = reinterpret_cast<BYTE *>(GetModuleHandleW(nullptr));
    auto module = GetModuleHandleW(L"kernel32.dll");
    if (!base || !module)
        return;
    auto nt =
        reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
    auto dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress)
        return;
    struct Api {
        const char *name;
        void *observer;
    };
    const Api calls[] = {{"CreateFileA", reinterpret_cast<void *>(&openA)},
                         {"CreateFileW", reinterpret_cast<void *>(&openW)},
                         {"EnterCriticalSection", reinterpret_cast<void *>(&enter)},
                         {"ReadFile", reinterpret_cast<void *>(&read)},
                         {"WaitForSingleObject", reinterpret_cast<void *>(&wait)},
                         {"WaitForSingleObjectEx", reinterpret_cast<void *>(&waitEx)},
                         {"WaitForMultipleObjects", reinterpret_cast<void *>(&waitMany)}};
    auto d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress);
    for (; d->Name; ++d) {
        auto dll = reinterpret_cast<char *>(base + d->Name);
        if (!d->OriginalFirstThunk)
            continue;
        bool events = !_stricmp(dll, "ws2_32.dll");
        if (!events && _stricmp(dll, "kernel32.dll"))
            continue;
        auto name = reinterpret_cast<IMAGE_THUNK_DATA *>(base + d->OriginalFirstThunk);
        auto slot = reinterpret_cast<void **>(base + d->FirstThunk);
        for (; name->u1.AddressOfData; ++name, ++slot) {
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal))
                continue;
            auto fn = reinterpret_cast<char *>(base + name->u1.AddressOfData + 2);
            if (events) {
                if (!eventFn && !strcmp(fn, "WSAWaitForMultipleEvents")) {
                    auto lib = GetModuleHandleW(L"ws2_32.dll");
                    auto proc = lib ? reinterpret_cast<void *>(GetProcAddress(lib, fn)) : nullptr;
                    if (proc && *slot == proc) {
                        eventFn = reinterpret_cast<EventFn>(proc);
                        if (!replaceSlot({slot, proc, reinterpret_cast<void *>(&waitEvents)}))
                            eventFn = nullptr;
                    }
                }
                continue;
            }
            for (auto &api : calls)
                if (!strcmp(fn, api.name)) {
                    auto original = reinterpret_cast<void *>(GetProcAddress(module, fn));
                    if (original && *slot == original)
                        replaceSlot({slot, original, api.observer});
                    break;
                }
        }
    }
}
struct ImageInfo;
HRESULT WINAPI fromFile(IDirect3DDevice9 *d, LPCSTR src, UINT width, UINT height, UINT levels, DWORD usage,
                        D3DFORMAT fmt, D3DPOOL pool, DWORD filter, DWORD mip, D3DCOLOR key, ImageInfo *info,
                        PALETTEENTRY *palette, IDirect3DTexture9 **out);
HRESULT WINAPI fromMemory(IDirect3DDevice9 *d, LPCVOID src, UINT size, UINT width, UINT height, UINT levels,
                          DWORD usage, D3DFORMAT fmt, D3DPOOL pool, DWORD filter, DWORD mip, D3DCOLOR key,
                          ImageInfo *info, PALETTEENTRY *palette, IDirect3DTexture9 **out);
decltype(&fromFile) file = nullptr;
decltype(&fromMemory) memory = nullptr;
HRESULT WINAPI fromFile(IDirect3DDevice9 *d, LPCSTR src, UINT width, UINT height, UINT levels, DWORD usage,
                        D3DFORMAT fmt, D3DPOOL pool, DWORD filter, DWORD mip, D3DCOLOR key, ImageInfo *info,
                        PALETTEENTRY *palette, IDirect3DTexture9 **out) {
    return observe(fphase::FileTexture, [&] {
        return file(d, src, width, height, levels, usage, fmt, pool, filter, mip, key, info, palette, out);
    });
}
HRESULT WINAPI fromMemory(IDirect3DDevice9 *d, LPCVOID src, UINT size, UINT width, UINT height, UINT levels,
                          DWORD usage, D3DFORMAT fmt, D3DPOOL pool, DWORD filter, DWORD mip, D3DCOLOR key,
                          ImageInfo *info, PALETTEENTRY *palette, IDirect3DTexture9 **out) {
    return observe(fphase::MemoryTexture, [&] {
        return memory(d, src, size, width, height, levels, usage, fmt, pool, filter, mip, key, info, palette,
                      out);
    });
}
template <class F> void texture(void **slot, HMODULE module, const char *fn, F &original, F observer) {
    if (original)
        return;
    auto proc = reinterpret_cast<void *>(GetProcAddress(module, fn));
    if (proc && *slot == proc) {
        original = reinterpret_cast<F>(proc);
        if (!replaceSlot({slot, proc, reinterpret_cast<void *>(observer)}))
            original = nullptr;
    }
}
}
