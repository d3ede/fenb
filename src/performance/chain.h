#pragma once
#include <d3d9.h>
#include <new>
#include "skeleton.h"
#include "sites.h"
#include "pages.h"
#include "material_states.hpp"
namespace ns9 {
inline std::atomic<unsigned> merged{};
template <class T> struct Chain : T {
    T *inner;
    explicit Chain(T *p) : inner(p) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (!out)
            return E_POINTER;
        if (id == __uuidof(IUnknown) || id == __uuidof(T)) {
            *out = static_cast<T *>(this);
            AddRef();
            return S_OK;
        }
        return inner->QueryInterface(id, out);
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return inner->AddRef();
    }
    ULONG STDMETHODCALLTYPE Release() override {
        // Children retain the inner proxy. GetDevice and GetDirect3D must keep
        // returning the same public identity after the caller drops its reference.
        return inner->Release();
    }
};
struct Device final : Chain<IDirect3DDevice9> {
    using Chain::Chain;
    pages::Pool pool{this, inner};
    float rows[84 * 4];
    UINT count = 0;
    bool scene = false, block = false, failed = false, escaped = false;
    const Site *stream = nullptr;
    // A changed loop must not turn off other palettes, pose jobs or geometry.
    unsigned rejectedSites = 0;
    static unsigned bit(const Site *s) {
        return 1u << unsigned(s - sites.entries);
    }
    UINT total = 0;
    const float *sourceRows = nullptr;
    const void *stackSlot = nullptr;
    DWORD owner = GetCurrentThreadId();
    bool ready() const {
        return scene && !block && !failed && performance::engineEnabled() && GetCurrentThreadId() == owner;
    }
    __forceinline HRESULT flush() {
        return count ? submit() : D3D_OK;
    }
    HRESULT submit() {
        if (!count)
            return D3D_OK;
        auto n = count;
        auto tag = stream;
        if (tag && n != total)
            rejectedSites |= bit(tag);
        count = total = 0;
        stream = nullptr;
        auto r = inner->SetVertexShaderConstantF(0, rows, n);
        if (FAILED(r)) {
            if (tag)
                rejectedSites |= bit(tag);
            if (r != D3DERR_INVALIDCALL)
                return r;
            r = D3D_OK;
            for (UINT i = 0; i < n; i += 3) {
                auto part = inner->SetVertexShaderConstantF(i, rows + i * 4, 3);
                if (FAILED(part))
                    r = part;
            }
        } else if (n > 3)
            merged.fetch_add(n / 3 - 1, std::memory_order_relaxed);
        return r;
    }
    static void destroy(IUnknown *view) noexcept {
        auto *device = static_cast<Device *>(view);
        device->flush();
        skeleton::state.scene = false;
        skeleton::state.advance();
        delete device;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        flush();
        auto hr = Chain::QueryInterface(id, out);
        if (SUCCEEDED(hr) && out && *out && id != __uuidof(IUnknown) && id != __uuidof(IDirect3DDevice9)) {
            pool.halt();
            escaped = failed = true;
            skeleton::state.scene = false;
        }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE BeginScene() override {
        pool.beginTiming();
        flush();
        if (!scene && !block && !escaped && performance::engineEnabled() && owner == GetCurrentThreadId())
            pool.begin();
        auto r = inner->BeginScene();
        if (SUCCEEDED(r)) {
            if (!scene && !block && !escaped && pool.status && GetCurrentThreadId() == owner)
                pool.passes.begin(inner, pool.frames);
            scene = true;
            if (!escaped && skeleton::sampler && ready())
                skeleton::state.scene = true;
        } else if (!scene)
            pool.closeTiming();
        return r;
    }
    HRESULT STDMETHODCALLTYPE EndScene() override {
        flush();
        scene = false;
        skeleton::state.scene = false;
        pool.passes.end();
        auto r = inner->EndScene();
        pool.closeTiming();
        return r;
    }
    HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS *p) override {
        flush();
        pool.beforeReset();
        scene = false;
        block = false;
        skeleton::state.scene = false;
        skeleton::state.advance();
        auto result = inner->Reset(p);
        pool.lost = FAILED(result);
        return result;
    }
    HRESULT STDMETHODCALLTYPE BeginStateBlock() override {
        flush();
        auto r = inner->BeginStateBlock();
        if (SUCCEEDED(r))
            block = true;
        return r;
    }
    HRESULT STDMETHODCALLTYPE EndStateBlock(IDirect3DStateBlock9 **p) override {
        flush();
        auto r = inner->EndStateBlock(p);
        if (SUCCEEDED(r))
            block = false;
        return r;
    }
    __declspec(noinline) HRESULT STDMETHODCALLTYPE SetVertexShaderConstantF(UINT start, const float *data,
                                                                            UINT n) override {
        UINT bxValue, diValue;
        __asm mov bxValue, ebx
        __asm mov diValue, edi
        const void *ret = _ReturnAddress();
        const void *slot = _AddressOfReturnAddress();
        return pool.passes.command(performance::ObjectTotals::Constants, [&]() -> HRESULT {
            if (count) {
                if (stream->ret == ret && start == count && n == 3 && sourceRows == data && stackSlot == slot) {
                    memcpy(rows + count * 4, data, 48);
                    count += 3;
                    return count == total ? submit() : D3D_OK;
                }
                submit();
            }
            if (!start && n == 3 && data && ready()) {
                const auto tag = sites.find(ret);
                if (tag && !(rejectedSites & bit(tag))) {
                    UINT amount = remaining(*tag, 0, data, slot, bxValue, diValue);
                    if (amount >= 4 && amount <= 28) {
                        stream = tag;
                        total = amount * 3;
                        sourceRows = data;
                        stackSlot = slot;
                        memcpy(rows, data, 48);
                        count = 3;
                        return D3D_OK;
                    }
                }
            }
            flush();
            return inner->SetVertexShaderConstantF(start, data, n);
        });
    }
    HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE kind, UINT n, const void *ptr,
                                              UINT stride) override {
        flush();
        return pool.passes.draw(kind, n, false, [&] { return inner->DrawPrimitiveUP(kind, n, ptr, stride); });
    }
#include "device.inc"
};
struct Factory final : Chain<IDirect3D9> {
    performance::AttachView attach;
    Factory(IDirect3D9 *p, performance::AttachView bind) : Chain(p), attach(bind) {}
    static void destroy(IUnknown *view) noexcept {
        delete static_cast<Factory *>(view);
    }
    HRESULT STDMETHODCALLTYPE CreateDevice(UINT adapter, D3DDEVTYPE type, HWND wnd, DWORD flags,
                                           D3DPRESENT_PARAMETERS *pp, IDirect3DDevice9 **result) override {
        auto hr = inner->CreateDevice(adapter, type, wnd, flags, pp, result);
        if (SUCCEEDED(hr) && result && *result && type == D3DDEVTYPE_HAL &&
            (flags & D3DCREATE_HARDWARE_VERTEXPROCESSING) &&
            !(flags & (D3DCREATE_MULTITHREADED | D3DCREATE_PUREDEVICE))) {
            D3DCAPS9 caps{};
            if (SUCCEEDED((*result)->GetDeviceCaps(&caps)) && caps.MaxVertexShaderConst >= 84 &&
                caps.VertexShaderVersion >= D3DVS_VERSION(2, 0)) {
                if (auto p = new (std::nothrow) Device(*result)) {
                    if (!attach(*result, p, Device::destroy)) {
                        delete p;
                        return hr;
                    }
                    *result = p;
                    p->pool.supported = (caps.DevCaps2 & D3DDEVCAPS2_STREAMOFFSET) != 0;
                    // Native FENB owns both animation call sites whenever it can validate the world bounds.
                    if (!performance::nativePoses())
                        skeleton::connect((BYTE *)sites.start, unsigned(sites.end - sites.start), sites.base);
                }
            }
        }
        return hr;
    }
#include "factory.inc"
};
}
