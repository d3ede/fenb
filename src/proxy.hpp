#pragma once
#ifdef FLYCAM_MODULE
#include "flycam/runtime.hpp"
#else
#include "runtime.hpp"
#endif

void WrapObject(REFIID iid, void** object, IUnknown* owner = nullptr);
IUnknown* UnwrapUnknown(IUnknown* object);
template<class T> T* Unwrap(T* p) { return static_cast<T*>(UnwrapUnknown(p)); }
template<class T> void Adopt(T** p, IUnknown* owner) {
    if (p && *p) WrapObject(__uuidof(T), reinterpret_cast<void**>(p), owner);
}
Runtime* RuntimeFor(IUnknown* wrapper);

#ifdef FENB_ENGINE_OPTIMIZATIONS
performance::RecordedStates* BlockFor(IUnknown*);
performance::IndexMirror* IndicesFor(IDirect3DIndexBuffer9*);
bool AttachProxyView(IUnknown* inner, IUnknown* view, void (*destroy)(IUnknown*) noexcept);
#endif
class ProxyLife {
public:
    ProxyLife(IUnknown* real, IUnknown* owner);
    virtual ~ProxyLife();
#ifdef FENB_ENGINE_OPTIMIZATIONS
    virtual performance::IndexMirror* indexCopy(){return nullptr;}
    virtual performance::RecordedStates* recorded() {return nullptr;}
    IUnknown* publicView_ = nullptr;
    void (*destroyView_)(IUnknown*) noexcept = nullptr;
#endif
    IUnknown* interfaceFor(REFIID iid) const {
#ifdef FENB_ENGINE_OPTIMIZATIONS
        // A base interface cannot provide the extra methods of an Ex interface.
        if (publicView_ && (iid == IID_IUnknown || iid == IID_IDirect3D9 || iid == IID_IDirect3DDevice9))
            return publicView_;
#endif
        return self_;
    }
    ULONG addRef() { return ++refs_; }
    ULONG release();
    HRESULT query(REFIID iid, void** out);
    void registerSelf(IUnknown* self);
    IUnknown* realBase_;
    IUnknown* owner_;
    IUnknown* self_ = nullptr;
    std::unique_ptr<Runtime> runtime_;
private:
    std::atomic<ULONG> refs_{1};
};

