HRESULT STDMETHODCALLTYPE RegisterSoftwareDevice(void *pInitializeFunction) override {
    return inner->RegisterSoftwareDevice(pInitializeFunction);
}
UINT STDMETHODCALLTYPE GetAdapterCount() override {
    return inner->GetAdapterCount();
}
HRESULT STDMETHODCALLTYPE GetAdapterIdentifier(UINT Adapter, DWORD Flags,
                                               D3DADAPTER_IDENTIFIER9 *pIdentifier) override {
    return inner->GetAdapterIdentifier(Adapter, Flags, pIdentifier);
}
UINT STDMETHODCALLTYPE GetAdapterModeCount(UINT Adapter, D3DFORMAT Format) override {
    return inner->GetAdapterModeCount(Adapter, Format);
}
HRESULT STDMETHODCALLTYPE EnumAdapterModes(UINT Adapter, D3DFORMAT Format, UINT Mode,
                                           D3DDISPLAYMODE *pMode) override {
    return inner->EnumAdapterModes(Adapter, Format, Mode, pMode);
}
HRESULT STDMETHODCALLTYPE GetAdapterDisplayMode(UINT Adapter, D3DDISPLAYMODE *pMode) override {
    return inner->GetAdapterDisplayMode(Adapter, pMode);
}
HRESULT STDMETHODCALLTYPE CheckDeviceType(UINT Adapter, D3DDEVTYPE DevType, D3DFORMAT AdapterFormat,
                                          D3DFORMAT BackBufferFormat, BOOL bWindowed) override {
    return inner->CheckDeviceType(Adapter, DevType, AdapterFormat, BackBufferFormat, bWindowed);
}
HRESULT STDMETHODCALLTYPE CheckDeviceFormat(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat,
                                            DWORD Usage, D3DRESOURCETYPE RType,
                                            D3DFORMAT CheckFormat) override {
    return inner->CheckDeviceFormat(Adapter, DeviceType, AdapterFormat, Usage, RType, CheckFormat);
}
HRESULT STDMETHODCALLTYPE CheckDeviceMultiSampleType(UINT Adapter, D3DDEVTYPE DeviceType,
                                                     D3DFORMAT SurfaceFormat, BOOL Windowed,
                                                     D3DMULTISAMPLE_TYPE MultiSampleType,
                                                     DWORD *pQualityLevels) override {
    return inner->CheckDeviceMultiSampleType(Adapter, DeviceType, SurfaceFormat, Windowed, MultiSampleType,
                                             pQualityLevels);
}
HRESULT STDMETHODCALLTYPE CheckDepthStencilMatch(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat,
                                                 D3DFORMAT RenderTargetFormat,
                                                 D3DFORMAT DepthStencilFormat) override {
    return inner->CheckDepthStencilMatch(Adapter, DeviceType, AdapterFormat, RenderTargetFormat,
                                         DepthStencilFormat);
}
HRESULT STDMETHODCALLTYPE CheckDeviceFormatConversion(UINT Adapter, D3DDEVTYPE DeviceType,
                                                      D3DFORMAT SourceFormat,
                                                      D3DFORMAT TargetFormat) override {
    return inner->CheckDeviceFormatConversion(Adapter, DeviceType, SourceFormat, TargetFormat);
}
HRESULT STDMETHODCALLTYPE GetDeviceCaps(UINT Adapter, D3DDEVTYPE DeviceType, D3DCAPS9 *pCaps) override {
    return inner->GetDeviceCaps(Adapter, DeviceType, pCaps);
}
HMONITOR STDMETHODCALLTYPE GetAdapterMonitor(UINT Adapter) override {
    return inner->GetAdapterMonitor(Adapter);
}
