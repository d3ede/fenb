#pragma once
#include "depth_resolve.hpp"

// Optional NVIDIA driver path. Function IDs/signatures are from NVIDIA's public NVAPI SDK:
// https://github.com/NVIDIA/nvapi/blob/main/nvapi_interface.h
// https://docs.nvidia.com/nvapi/group__dx.html
// No NVAPI redistributable, executable patch, CPU depth readback or replacement game depth surface.
class DepthCopy {
    using Resource = int(__cdecl *)(IDirect3DResource9 *);
    using Copy = int(__cdecl *)(IDirect3DDevice9 *, IDirect3DResource9 *, const RECT *, IDirect3DResource9 *,
                                const RECT *, D3DTEXTUREFILTERTYPE);
    // RegisterResource is not reference-counted by the driver. Two independent snapshots may
    // share the same game depth surface, so registration and API lifetime need shared ownership.
    struct Backend {
        HMODULE module = nullptr;
        Resource registerResource = nullptr, unregisterResource = nullptr;
        Copy copy = nullptr;
        int(__cdecl *unload)() = nullptr;
        bool initialized = false;
        std::mutex mutex;
        std::unordered_map<IDirect3DResource9 *, unsigned> references;
        bool initialize() {
            module = LoadLibraryExW(L"nvapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!module)
                return false;
            auto query =
                reinterpret_cast<void *(__cdecl *)(unsigned)>(GetProcAddress(module, "nvapi_QueryInterface"));
            if (!query)
                return false;
            auto init = reinterpret_cast<int(__cdecl *)()>(query(0x0150e828));
            unload = reinterpret_cast<int(__cdecl *)()>(query(0xd22bdd7e));
            registerResource = reinterpret_cast<Resource>(query(0xa064bdfc));
            unregisterResource = reinterpret_cast<Resource>(query(0xbb2b17aa));
            copy = reinterpret_cast<Copy>(query(0x22de03aa));
            initialized = init && unload && registerResource && unregisterResource && copy && init() == 0;
            return initialized;
        }
        bool acquire(IDirect3DResource9 *resource) {
            std::lock_guard lock(mutex);
            auto it = references.find(resource);
            if (it != references.end()) {
                ++it->second;
                return true;
            }
            if (registerResource(resource) != 0)
                return false;
            references.emplace(resource, 1);
            return true;
        }
        void release(IDirect3DResource9 *resource) {
            std::lock_guard lock(mutex);
            auto it = references.find(resource);
            if (it == references.end())
                return;
            if (--it->second == 0) {
                unregisterResource(resource);
                references.erase(it);
            }
        }
        ~Backend() {
            if (initialized)
                unload();
            if (module)
                FreeLibrary(module);
        }
        static std::shared_ptr<Backend> get() {
            static std::mutex gate;
            static std::weak_ptr<Backend> shared;
            std::lock_guard lock(gate);
            auto backend = shared.lock();
            if (!backend) {
                backend = std::make_shared<Backend>();
                if (!backend->initialize())
                    return {};
                shared = backend;
            }
            return backend;
        }
    };
    IDirect3DDevice9 *device_;
    std::shared_ptr<Backend> backend_;
    bool attempted_ = false, ready_ = false;
    bool sourceRegistered_ = false, destinationRegistered_ = false;
    ULONGLONG retryAfter_ = 0;
    bool retry(const char *reason) {
        invalidate();
        attempted_ = true;
        retryAfter_ = GetTickCount64() + 2000;
        Log(reason);
        return false;
    }
    Com<IDirect3DSurface9> source_;
    Com<IDirect3DTexture9> texture_;
    UINT width_ = 0, height_ = 0;
    unsigned bits_ = 16;
    Com<IDirect3DPixelShader9> sample_;
    std::unique_ptr<depth_detail::Comparison> comparison_;
    bool resz_ = false;
    D3DFORMAT testedFormat_ = D3DFMT_UNKNOWN;
    D3DMULTISAMPLE_TYPE testedSamples_ = D3DMULTISAMPLE_NONE;
    DWORD testedQuality_ = 0;
    bool verified_ = false;
    bool portableOnly_ = false;

    bool verifiedResz(const D3DSURFACE_DESC &desc) {
        if (testedFormat_ != desc.Format || testedSamples_ != desc.MultiSampleType ||
            testedQuality_ != desc.MultiSampleQuality) {
            testedFormat_ = desc.Format;
            testedSamples_ = desc.MultiSampleType;
            testedQuality_ = desc.MultiSampleQuality;
            verified_ = depth_detail::setup(device_) && depth_detail::verifyResz(device_, desc, sample_);
        }
        return verified_;
    }

    bool select(const D3DSURFACE_DESC &desc) {
        using namespace depth_detail;
        D3DDEVICE_CREATION_PARAMETERS p{};
        D3DADAPTER_IDENTIFIER9 adapter{};
        D3DDISPLAYMODE mode{};
        Com<IDirect3D9> root;
        const bool identified = !portableOnly_ && SUCCEEDED(device_->GetCreationParameters(&p)) &&
                                SUCCEEDED(device_->GetDirect3D(root.out())) &&
                                SUCCEEDED(root->GetAdapterIdentifier(p.AdapterOrdinal, 0, &adapter));
        // NVAPI can report success for D16 -> INTZ while reinterpreting
        // adjacent 16-bit samples. Let verified RESZ or depth comparisons handle D16.
        if (identified && desc.Format != D3DFMT_D16 && adapter.VendorId == 0x10de) {
            if (!backend_)
                backend_ = Backend::get();
            if (backend_ && SUCCEEDED(device_->CreateTexture(width_, height_, 1, D3DUSAGE_DEPTHSTENCIL, intz,
                                                             D3DPOOL_DEFAULT, texture_.out(), nullptr))) {
                sourceRegistered_ = backend_->acquire(source_);
                destinationRegistered_ = sourceRegistered_ && backend_->acquire(texture_);
                if (destinationRegistered_) {
                    Log("Depth: using NVIDIA NVAPI.");
                    return true;
                }
                if (sourceRegistered_)
                    backend_->release(source_);
                sourceRegistered_ = false;
            }
        }
        if (FAILED(device_->CreatePixelShader(ShaderDepthSample, sample_.out())))
            return false;
        if (identified && SUCCEEDED(root->GetAdapterDisplayMode(p.AdapterOrdinal, &mode)) &&
            SUCCEEDED(root->CheckDeviceFormat(p.AdapterOrdinal, p.DeviceType, mode.Format,
                                              D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE, resz)) &&
            SUCCEEDED(root->CheckDeviceFormat(p.AdapterOrdinal, p.DeviceType, mode.Format,
                                              D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, intz)) &&
            verifiedResz(desc) &&
            SUCCEEDED(device_->CreateTexture(width_, height_, 1, D3DUSAGE_DEPTHSTENCIL, intz, D3DPOOL_DEFAULT,
                                             texture_.out(), nullptr))) {
            resz_ = true;
            Log("Depth: using verified RESZ to INTZ.");
            return true;
        }
        comparison_ = std::make_unique<Comparison>();
        if (!comparison_->create(device_, desc, texture_))
            return false;
        Log("Depth: using D3D9 depth comparisons.");
        return true;
    }

  public:
    explicit DepthCopy(IDirect3DDevice9 *device) : device_(device) {}
    friend struct DepthCopyFixture;
    ~DepthCopy() {
        invalidate();
    }
    void invalidate() {
        retryAfter_ = 0;
        if (sourceRegistered_)
            backend_->release(source_);
        if (destinationRegistered_)
            backend_->release(texture_);
        sourceRegistered_ = destinationRegistered_ = false;
        comparison_.reset();
        sample_.out();
        resz_ = false;
        source_.out();
        texture_.out();
        width_ = height_ = 0;
        attempted_ = ready_ = false;
    }
    void beginFrame(bool enabled) {
        attempted_ = ready_ = false;
        if (!enabled)
            invalidate();
    }
    bool capture(UINT width, UINT height, IDirect3DSurface9 *worldSource = nullptr) {
        if (retryAfter_) {
            if (GetTickCount64() < retryAfter_)
                return false;
            retryAfter_ = 0;
        }
        if (attempted_)
            return ready_;
        attempted_ = true;
        Com<IDirect3DSurface9> source;
        if (worldSource) {
            source.p = worldSource;
            source->AddRef();
        }
        D3DSURFACE_DESC desc{};
        if ((!source.p && FAILED(device_->GetDepthStencilSurface(source.out()))) ||
            FAILED(source->GetDesc(&desc)) || desc.Width != width || desc.Height != height ||
            (desc.Format != D3DFMT_D16 && desc.Format != D3DFMT_D24X8 && desc.Format != D3DFMT_D24S8))
            return false;
        StateGuard state(device_);
        if (!state.valid())
            return false;
        if (source_.p != source.p || width != width_ || height != height_) {
            invalidate();
            attempted_ = true;
            source_.p = source.p;
            source_->AddRef();
            width_ = width;
            height_ = height;
            bits_ = desc.Format == D3DFMT_D16 ? 16 : 24;
            if (!select(desc))
                return retry("Depth: no compatible resolve target.");
        }
        if (worldSource && FAILED(device_->SetDepthStencilSurface(source_)))
            return false;
        if (destinationRegistered_) {
            ready_ = backend_->copy(device_, source_, nullptr, texture_, nullptr, D3DTEXF_NONE) == 0;
            return ready_ || retry("Depth: NVIDIA resolve failed, refreshing registrations in two seconds.");
        }
        if (!state.detachExtraTargets() || !depth_detail::setup(device_))
            return false;
        if (resz_) {
            ready_ = depth_detail::resolve(device_, texture_, sample_);
            if (ready_)
                return true;
            // A successful small probe cannot guarantee the full-size resolve.
            verified_ = resz_ = false;
            comparison_ = std::make_unique<depth_detail::Comparison>();
            if (!comparison_->create(device_, desc, texture_))
                return retry("Depth: RESZ failed and comparison target unavailable.");
        }
        ready_ = comparison_->capture(device_, texture_, sample_, width_, height_, bits_);
        return ready_ || retry("Depth: D3D9 resolve failed, retrying in two seconds.");
    }
    IDirect3DTexture9 *texture() const {
        return ready_ ? texture_.p : nullptr;
    }
    size_t bytes() const {
        return texture_.p ? size_t(width_) * height_ * 4 +
                                (comparison_ ? comparison_->scratchBytes(width_, height_) : 0)
                          : 0;
    }
    float quantum() const {
        return bits_ == 24 ? 1.f / 16777215.f : 1.f / 65535.f;
    }
};
