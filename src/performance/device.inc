HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override {
    flush();
    return inner->TestCooperativeLevel();
}
UINT STDMETHODCALLTYPE GetAvailableTextureMem() override {
    flush();
    return inner->GetAvailableTextureMem();
}
HRESULT STDMETHODCALLTYPE EvictManagedResources() override {
    flush();
    return inner->EvictManagedResources();
}
HRESULT STDMETHODCALLTYPE GetDirect3D(IDirect3D9 **ppD3D9) override {
    flush();
    return inner->GetDirect3D(ppD3D9);
}
HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS9 *pCaps) override {
    flush();
    return inner->GetDeviceCaps(pCaps);
}
HRESULT STDMETHODCALLTYPE GetDisplayMode(UINT iSwapChain, D3DDISPLAYMODE *pMode) override {
    flush();
    return inner->GetDisplayMode(iSwapChain, pMode);
}
HRESULT STDMETHODCALLTYPE GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS *pParameters) override {
    flush();
    return inner->GetCreationParameters(pParameters);
}
HRESULT STDMETHODCALLTYPE SetCursorProperties(UINT XHotSpot, UINT YHotSpot,
                                              IDirect3DSurface9 *pCursorBitmap) override {
    flush();
    return inner->SetCursorProperties(XHotSpot, YHotSpot, pCursorBitmap);
}
void STDMETHODCALLTYPE SetCursorPosition(int X, int Y, DWORD Flags) override {
    flush();
    return inner->SetCursorPosition(X, Y, Flags);
}
BOOL STDMETHODCALLTYPE ShowCursor(BOOL bShow) override {
    flush();
    return inner->ShowCursor(bShow);
}
HRESULT STDMETHODCALLTYPE CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS *pPresentationParameters,
                                                    IDirect3DSwapChain9 **pSwapChain) override {
    flush();
    return inner->CreateAdditionalSwapChain(pPresentationParameters, pSwapChain);
}
HRESULT STDMETHODCALLTYPE GetSwapChain(UINT iSwapChain, IDirect3DSwapChain9 **pSwapChain) override {
    flush();
    return inner->GetSwapChain(iSwapChain, pSwapChain);
}
UINT STDMETHODCALLTYPE GetNumberOfSwapChains() override {
    flush();
    return inner->GetNumberOfSwapChains();
}
HRESULT STDMETHODCALLTYPE Present(CONST RECT *pSourceRect, CONST RECT *pDestRect, HWND hDestWindowOverride,
                                  CONST RGNDATA *pDirtyRegion) override {
    flush();
    pool.mouseBound = available();
    pool.merges = merged.load(std::memory_order_relaxed) + performance::portableMerges;
    pool.endFrame(performance::engineEnabled() && !escaped && !failed, skeleton::state.calls,
                  skeleton::state.hits);
    skeleton::state.advance();
    auto entered = pool.now();
    HRESULT result;
    {
        fphase::Scope phase(fphase::Present);
        result = inner->Present(pSourceRect, pDestRect, hDestWindowOverride, pDirtyRegion);
    }
    pool.presented(entered, result);
    if (result == D3DERR_DEVICELOST)
        pool.lost = true;
    return result;
}
HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT iSwapChain, UINT iBackBuffer, D3DBACKBUFFER_TYPE Type,
                                        IDirect3DSurface9 **ppBackBuffer) override {
    flush();
    return inner->GetBackBuffer(iSwapChain, iBackBuffer, Type, ppBackBuffer);
}
HRESULT STDMETHODCALLTYPE GetRasterStatus(UINT iSwapChain, D3DRASTER_STATUS *pRasterStatus) override {
    flush();
    return inner->GetRasterStatus(iSwapChain, pRasterStatus);
}
HRESULT STDMETHODCALLTYPE SetDialogBoxMode(BOOL bEnableDialogs) override {
    flush();
    return inner->SetDialogBoxMode(bEnableDialogs);
}
void STDMETHODCALLTYPE SetGammaRamp(UINT iSwapChain, DWORD Flags, CONST D3DGAMMARAMP *pRamp) override {
    flush();
    return inner->SetGammaRamp(iSwapChain, Flags, pRamp);
}
void STDMETHODCALLTYPE GetGammaRamp(UINT iSwapChain, D3DGAMMARAMP *pRamp) override {
    flush();
    return inner->GetGammaRamp(iSwapChain, pRamp);
}
HRESULT STDMETHODCALLTYPE CreateTexture(UINT Width, UINT Height, UINT Levels, DWORD Usage, D3DFORMAT Format,
                                        D3DPOOL Pool, IDirect3DTexture9 **ppTexture,
                                        HANDLE *pSharedHandle) override {
    flush();
    fphase::Scope phase(fphase::Resource);
    fphase::add(fphase::Textures);
    ++pool.textureCreates;
    return inner->CreateTexture(Width, Height, Levels, Usage, Format, Pool, ppTexture, pSharedHandle);
}
HRESULT STDMETHODCALLTYPE CreateVolumeTexture(UINT Width, UINT Height, UINT Depth, UINT Levels, DWORD Usage,
                                              D3DFORMAT Format, D3DPOOL Pool,
                                              IDirect3DVolumeTexture9 **ppVolumeTexture,
                                              HANDLE *pSharedHandle) override {
    flush();
    fphase::Scope phase(fphase::Resource);
    fphase::add(fphase::Textures);
    return inner->CreateVolumeTexture(Width, Height, Depth, Levels, Usage, Format, Pool, ppVolumeTexture,
                                      pSharedHandle);
}
HRESULT STDMETHODCALLTYPE CreateCubeTexture(UINT EdgeLength, UINT Levels, DWORD Usage, D3DFORMAT Format,
                                            D3DPOOL Pool, IDirect3DCubeTexture9 **ppCubeTexture,
                                            HANDLE *pSharedHandle) override {
    flush();
    fphase::Scope phase(fphase::Resource);
    fphase::add(fphase::Textures);
    return inner->CreateCubeTexture(EdgeLength, Levels, Usage, Format, Pool, ppCubeTexture, pSharedHandle);
}
HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT Length, DWORD Usage, DWORD FVF, D3DPOOL Pool,
                                             IDirect3DVertexBuffer9 **ppVertexBuffer,
                                             HANDLE *pSharedHandle) override {
    flush();
    fphase::Scope phase(fphase::Resource);
    fphase::add(fphase::Buffers);
    auto result = inner->CreateVertexBuffer(Length, Usage, FVF, Pool, ppVertexBuffer, pSharedHandle);
    if (SUCCEEDED(result) && !pSharedHandle && owner == GetCurrentThreadId() && !escaped &&
        Pool == D3DPOOL_MANAGED && Usage == D3DUSAGE_WRITEONLY && FVF == pages::skin)
        pool.wrap(ppVertexBuffer, Length);
    return result;
}
HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT Length, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool,
                                            IDirect3DIndexBuffer9 **ppIndexBuffer,
                                            HANDLE *pSharedHandle) override {
    flush();
    fphase::Scope phase(fphase::Resource);
    fphase::add(fphase::Buffers);
    return inner->CreateIndexBuffer(Length, Usage, Format, Pool, ppIndexBuffer, pSharedHandle);
}
HRESULT STDMETHODCALLTYPE CreateRenderTarget(UINT Width, UINT Height, D3DFORMAT Format,
                                             D3DMULTISAMPLE_TYPE MultiSample, DWORD MultisampleQuality,
                                             BOOL Lockable, IDirect3DSurface9 **ppSurface,
                                             HANDLE *pSharedHandle) override {
    flush();
    return inner->CreateRenderTarget(Width, Height, Format, MultiSample, MultisampleQuality, Lockable,
                                     ppSurface, pSharedHandle);
}
HRESULT STDMETHODCALLTYPE CreateDepthStencilSurface(UINT Width, UINT Height, D3DFORMAT Format,
                                                    D3DMULTISAMPLE_TYPE MultiSample, DWORD MultisampleQuality,
                                                    BOOL Discard, IDirect3DSurface9 **ppSurface,
                                                    HANDLE *pSharedHandle) override {
    flush();
    return inner->CreateDepthStencilSurface(Width, Height, Format, MultiSample, MultisampleQuality, Discard,
                                            ppSurface, pSharedHandle);
}
HRESULT STDMETHODCALLTYPE UpdateSurface(IDirect3DSurface9 *pSourceSurface, CONST RECT *pSourceRect,
                                        IDirect3DSurface9 *pDestinationSurface,
                                        CONST POINT *pDestPoint) override {
    flush();
    return inner->UpdateSurface(pSourceSurface, pSourceRect, pDestinationSurface, pDestPoint);
}
HRESULT STDMETHODCALLTYPE UpdateTexture(IDirect3DBaseTexture9 *pSourceTexture,
                                        IDirect3DBaseTexture9 *pDestinationTexture) override {
    flush();
    return inner->UpdateTexture(pSourceTexture, pDestinationTexture);
}
HRESULT STDMETHODCALLTYPE GetRenderTargetData(IDirect3DSurface9 *pRenderTarget,
                                              IDirect3DSurface9 *pDestSurface) override {
    flush();
    return inner->GetRenderTargetData(pRenderTarget, pDestSurface);
}
HRESULT STDMETHODCALLTYPE GetFrontBufferData(UINT iSwapChain, IDirect3DSurface9 *pDestSurface) override {
    flush();
    return inner->GetFrontBufferData(iSwapChain, pDestSurface);
}
HRESULT STDMETHODCALLTYPE StretchRect(IDirect3DSurface9 *pSourceSurface, CONST RECT *pSourceRect,
                                      IDirect3DSurface9 *pDestSurface, CONST RECT *pDestRect,
                                      D3DTEXTUREFILTERTYPE Filter) override {
    flush();
    return inner->StretchRect(pSourceSurface, pSourceRect, pDestSurface, pDestRect, Filter);
}
HRESULT STDMETHODCALLTYPE ColorFill(IDirect3DSurface9 *pSurface, CONST RECT *pRect, D3DCOLOR color) override {
    flush();
    return inner->ColorFill(pSurface, pRect, color);
}
HRESULT STDMETHODCALLTYPE CreateOffscreenPlainSurface(UINT Width, UINT Height, D3DFORMAT Format, D3DPOOL Pool,
                                                      IDirect3DSurface9 **ppSurface,
                                                      HANDLE *pSharedHandle) override {
    flush();
    return inner->CreateOffscreenPlainSurface(Width, Height, Format, Pool, ppSurface, pSharedHandle);
}
HRESULT STDMETHODCALLTYPE SetRenderTarget(DWORD RenderTargetIndex,
                                          IDirect3DSurface9 *pRenderTarget) override {
    flush();
    auto hr = inner->SetRenderTarget(RenderTargetIndex, pRenderTarget);
    if (!RenderTargetIndex && SUCCEEDED(hr))
        pool.passes.target(inner);
    return hr;
}
HRESULT STDMETHODCALLTYPE GetRenderTarget(DWORD RenderTargetIndex,
                                          IDirect3DSurface9 **ppRenderTarget) override {
    flush();
    return inner->GetRenderTarget(RenderTargetIndex, ppRenderTarget);
}
HRESULT STDMETHODCALLTYPE SetDepthStencilSurface(IDirect3DSurface9 *pNewZStencil) override {
    flush();
    return inner->SetDepthStencilSurface(pNewZStencil);
}
HRESULT STDMETHODCALLTYPE GetDepthStencilSurface(IDirect3DSurface9 **ppZStencilSurface) override {
    flush();
    return inner->GetDepthStencilSurface(ppZStencilSurface);
}
HRESULT STDMETHODCALLTYPE Clear(DWORD Count, CONST D3DRECT *pRects, DWORD Flags, D3DCOLOR Color, float Z,
                                DWORD Stencil) override {
    flush();
    return inner->Clear(Count, pRects, Flags, Color, Z, Stencil);
}
HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE State, CONST D3DMATRIX *pMatrix) override {
    return pool.passes.command(performance::ObjectTotals::Transform, [&]() -> HRESULT {
        flush();
        return inner->SetTransform(State, pMatrix);
    });
}
HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE State, D3DMATRIX *pMatrix) override {
    flush();
    return inner->GetTransform(State, pMatrix);
}
HRESULT STDMETHODCALLTYPE MultiplyTransform(D3DTRANSFORMSTATETYPE state, CONST D3DMATRIX *matrix) override {
    return pool.passes.command(performance::ObjectTotals::Transform, [&]() -> HRESULT {
        flush();
        return inner->MultiplyTransform(state, matrix);
    });
}
HRESULT STDMETHODCALLTYPE SetViewport(CONST D3DVIEWPORT9 *pViewport) override {
    flush();
    return inner->SetViewport(pViewport);
}
HRESULT STDMETHODCALLTYPE GetViewport(D3DVIEWPORT9 *pViewport) override {
    flush();
    return inner->GetViewport(pViewport);
}
HRESULT STDMETHODCALLTYPE SetMaterial(CONST D3DMATERIAL9 *pMaterial) override {
    return pool.passes.command(performance::ObjectTotals::State, [&]() -> HRESULT {
        flush();
        return inner->SetMaterial(pMaterial);
    });
}
HRESULT STDMETHODCALLTYPE GetMaterial(D3DMATERIAL9 *pMaterial) override {
    flush();
    return inner->GetMaterial(pMaterial);
}
HRESULT STDMETHODCALLTYPE SetLight(DWORD Index, CONST D3DLIGHT9 *light) override {
    flush();
    return inner->SetLight(Index, light);
}
HRESULT STDMETHODCALLTYPE GetLight(DWORD Index, D3DLIGHT9 *light) override {
    flush();
    return inner->GetLight(Index, light);
}
HRESULT STDMETHODCALLTYPE LightEnable(DWORD Index, BOOL Enable) override {
    flush();
    return inner->LightEnable(Index, Enable);
}
HRESULT STDMETHODCALLTYPE GetLightEnable(DWORD Index, BOOL *pEnable) override {
    flush();
    return inner->GetLightEnable(Index, pEnable);
}
HRESULT STDMETHODCALLTYPE SetClipPlane(DWORD Index, CONST float *pPlane) override {
    flush();
    return inner->SetClipPlane(Index, pPlane);
}
HRESULT STDMETHODCALLTYPE GetClipPlane(DWORD Index, float *pPlane) override {
    flush();
    return inner->GetClipPlane(Index, pPlane);
}
HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE State, DWORD Value) override {
    return pool.passes.command(performance::ObjectTotals::State, [&]() -> HRESULT {
        flush();
#ifdef TEST_STATES
        if (verifySet && ready() && fxAllowed) {
            DWORD real = 0;
            if (SUCCEEDED(inner->GetRenderState(State, &real)) && real == Value)
                return D3D_OK;
        }
#endif
        if (performance::MaterialStates::repeat(inner, State, Value))
            return D3D_OK;
        return inner->SetRenderState(State, Value);
    });
}
HRESULT STDMETHODCALLTYPE GetRenderState(D3DRENDERSTATETYPE State, DWORD *pValue) override {
    flush();
    return inner->GetRenderState(State, pValue);
}
HRESULT STDMETHODCALLTYPE CreateStateBlock(D3DSTATEBLOCKTYPE Type, IDirect3DStateBlock9 **ppSB) override {
    flush();
    return inner->CreateStateBlock(Type, ppSB);
}
HRESULT STDMETHODCALLTYPE SetClipStatus(CONST D3DCLIPSTATUS9 *pClipStatus) override {
    flush();
    return inner->SetClipStatus(pClipStatus);
}
HRESULT STDMETHODCALLTYPE GetClipStatus(D3DCLIPSTATUS9 *pClipStatus) override {
    flush();
    return inner->GetClipStatus(pClipStatus);
}
HRESULT STDMETHODCALLTYPE GetTexture(DWORD Stage, IDirect3DBaseTexture9 **ppTexture) override {
    flush();
    return inner->GetTexture(Stage, ppTexture);
}
HRESULT STDMETHODCALLTYPE SetTexture(DWORD Stage, IDirect3DBaseTexture9 *pTexture) override {
    return pool.passes.command(performance::ObjectTotals::Texture, [&]() -> HRESULT {
        flush();
        return inner->SetTexture(Stage, pTexture);
    });
}
HRESULT STDMETHODCALLTYPE GetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type,
                                               DWORD *pValue) override {
    flush();
    return inner->GetTextureStageState(Stage, Type, pValue);
}
HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type,
                                               DWORD Value) override {
    return pool.passes.command(performance::ObjectTotals::State, [&]() -> HRESULT {
        flush();
#ifdef TEST_STATES
        if (verifySet && ready() && fxAllowed) {
            DWORD real = 0;
            if (SUCCEEDED(inner->GetTextureStageState(Stage, Type, &real)) && real == Value)
                return D3D_OK;
        }
#endif
        if (performance::MaterialStates::repeat(inner, Stage, Type, Value))
            return D3D_OK;
        return inner->SetTextureStageState(Stage, Type, Value);
    });
}
HRESULT STDMETHODCALLTYPE GetSamplerState(DWORD Sampler, D3DSAMPLERSTATETYPE Type, DWORD *pValue) override {
    flush();
    return inner->GetSamplerState(Sampler, Type, pValue);
}
HRESULT STDMETHODCALLTYPE SetSamplerState(DWORD Sampler, D3DSAMPLERSTATETYPE Type, DWORD Value) override {
    return pool.passes.command(performance::ObjectTotals::State, [&]() -> HRESULT {
        flush();
#ifdef TEST_STATES
        if (verifySet && ready() && fxAllowed) {
            DWORD real = 0;
            if (SUCCEEDED(inner->GetSamplerState(Sampler, Type, &real)) && real == Value)
                return D3D_OK;
        }
#endif
        if (performance::MaterialStates::repeat(inner, Sampler, Type, Value))
            return D3D_OK;
        return inner->SetSamplerState(Sampler, Type, Value);
    });
}
HRESULT STDMETHODCALLTYPE ValidateDevice(DWORD *pNumPasses) override {
    flush();
    return inner->ValidateDevice(pNumPasses);
}
HRESULT STDMETHODCALLTYPE SetPaletteEntries(UINT PaletteNumber, CONST PALETTEENTRY *pEntries) override {
    flush();
    return inner->SetPaletteEntries(PaletteNumber, pEntries);
}
HRESULT STDMETHODCALLTYPE GetPaletteEntries(UINT PaletteNumber, PALETTEENTRY *pEntries) override {
    flush();
    return inner->GetPaletteEntries(PaletteNumber, pEntries);
}
HRESULT STDMETHODCALLTYPE SetCurrentTexturePalette(UINT PaletteNumber) override {
    flush();
    return inner->SetCurrentTexturePalette(PaletteNumber);
}
HRESULT STDMETHODCALLTYPE GetCurrentTexturePalette(UINT *PaletteNumber) override {
    flush();
    return inner->GetCurrentTexturePalette(PaletteNumber);
}
HRESULT STDMETHODCALLTYPE SetScissorRect(CONST RECT *pRect) override {
    flush();
    return inner->SetScissorRect(pRect);
}
HRESULT STDMETHODCALLTYPE GetScissorRect(RECT *pRect) override {
    flush();
    return inner->GetScissorRect(pRect);
}
HRESULT STDMETHODCALLTYPE SetSoftwareVertexProcessing(BOOL bSoftware) override {
    flush();
    return inner->SetSoftwareVertexProcessing(bSoftware);
}
BOOL STDMETHODCALLTYPE GetSoftwareVertexProcessing() override {
    flush();
    return inner->GetSoftwareVertexProcessing();
}
HRESULT STDMETHODCALLTYPE SetNPatchMode(float nSegments) override {
    flush();
    return inner->SetNPatchMode(nSegments);
}
float STDMETHODCALLTYPE GetNPatchMode() override {
    flush();
    return inner->GetNPatchMode();
}
HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex,
                                        UINT PrimitiveCount) override {
    flush();
    return pool.passes.draw(PrimitiveType, PrimitiveCount, false, [&] {
        return inner->DrawPrimitive(PrimitiveType, StartVertex, PrimitiveCount);
    });
}
HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE kind, INT BaseVertexIndex,
                                               UINT MinVertexIndex, UINT NumVertices, UINT startIndex,
                                               UINT primCount) override {
    flush();
    return pool.passes.draw(kind, primCount, true, [&] {
        return inner->DrawIndexedPrimitive(kind, BaseVertexIndex, MinVertexIndex, NumVertices, startIndex,
                                           primCount);
    });
}
HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE PrimitiveType, UINT MinVertexIndex,
                                                 UINT NumVertices, UINT PrimitiveCount,
                                                 CONST void *pIndexData, D3DFORMAT IndexDataFormat,
                                                 CONST void *pVertexStreamZeroData,
                                                 UINT VertexStreamZeroStride) override {
    flush();
    return pool.passes.draw(PrimitiveType, PrimitiveCount, true, [&] {
        return inner->DrawIndexedPrimitiveUP(PrimitiveType, MinVertexIndex, NumVertices, PrimitiveCount,
                                             pIndexData, IndexDataFormat, pVertexStreamZeroData,
                                             VertexStreamZeroStride);
    });
}
HRESULT STDMETHODCALLTYPE ProcessVertices(UINT SrcStartIndex, UINT DestIndex, UINT VertexCount,
                                          IDirect3DVertexBuffer9 *pDestBuffer,
                                          IDirect3DVertexDeclaration9 *pVertexDecl, DWORD Flags) override {
    flush();
    auto b = pool.lookup(pDestBuffer);
    if (b)
        pool.retire(b);
    return inner->ProcessVertices(SrcStartIndex, DestIndex, VertexCount, b ? b->actual : pDestBuffer,
                                  pVertexDecl, Flags);
}
HRESULT STDMETHODCALLTYPE CreateVertexDeclaration(CONST D3DVERTEXELEMENT9 *pVertexElements,
                                                  IDirect3DVertexDeclaration9 **ppDecl) override {
    flush();
    return inner->CreateVertexDeclaration(pVertexElements, ppDecl);
}
HRESULT STDMETHODCALLTYPE SetVertexDeclaration(IDirect3DVertexDeclaration9 *pDecl) override {
    return pool.passes.command(performance::ObjectTotals::Shader, [&]() -> HRESULT {
        flush();
        auto hr = inner->SetVertexDeclaration(pDecl);
        if (!block && SUCCEEDED(hr))
            pool.passes.format(0);
        return hr;
    });
}
HRESULT STDMETHODCALLTYPE GetVertexDeclaration(IDirect3DVertexDeclaration9 **ppDecl) override {
    flush();
    return inner->GetVertexDeclaration(ppDecl);
}
HRESULT STDMETHODCALLTYPE SetFVF(DWORD FVF) override {
    return pool.passes.command(performance::ObjectTotals::Shader, [&]() -> HRESULT {
        flush();
        auto hr = inner->SetFVF(FVF);
        if (!block && SUCCEEDED(hr))
            pool.passes.format(FVF);
        return hr;
    });
}
HRESULT STDMETHODCALLTYPE GetFVF(DWORD *pFVF) override {
    flush();
    return inner->GetFVF(pFVF);
}
HRESULT STDMETHODCALLTYPE CreateVertexShader(CONST DWORD *pFunction,
                                             IDirect3DVertexShader9 **ppShader) override {
    flush();
    return inner->CreateVertexShader(pFunction, ppShader);
}
HRESULT STDMETHODCALLTYPE SetVertexShader(IDirect3DVertexShader9 *pShader) override {
    return pool.passes.command(performance::ObjectTotals::Shader, [&]() -> HRESULT {
        flush();
        return inner->SetVertexShader(pShader);
    });
}
HRESULT STDMETHODCALLTYPE GetVertexShader(IDirect3DVertexShader9 **ppShader) override {
    flush();
    return inner->GetVertexShader(ppShader);
}
HRESULT STDMETHODCALLTYPE GetVertexShaderConstantF(UINT StartRegister, float *pConstantData,
                                                   UINT Vector4fCount) override {
    flush();
    return inner->GetVertexShaderConstantF(StartRegister, pConstantData, Vector4fCount);
}
HRESULT STDMETHODCALLTYPE SetVertexShaderConstantI(UINT StartRegister, CONST int *pConstantData,
                                                   UINT Vector4iCount) override {
    flush();
    return inner->SetVertexShaderConstantI(StartRegister, pConstantData, Vector4iCount);
}
HRESULT STDMETHODCALLTYPE GetVertexShaderConstantI(UINT StartRegister, int *pConstantData,
                                                   UINT Vector4iCount) override {
    flush();
    return inner->GetVertexShaderConstantI(StartRegister, pConstantData, Vector4iCount);
}
HRESULT STDMETHODCALLTYPE SetVertexShaderConstantB(UINT StartRegister, CONST BOOL *pConstantData,
                                                   UINT BoolCount) override {
    flush();
    return inner->SetVertexShaderConstantB(StartRegister, pConstantData, BoolCount);
}
HRESULT STDMETHODCALLTYPE GetVertexShaderConstantB(UINT StartRegister, BOOL *pConstantData,
                                                   UINT BoolCount) override {
    flush();
    return inner->GetVertexShaderConstantB(StartRegister, pConstantData, BoolCount);
}
HRESULT STDMETHODCALLTYPE SetStreamSource(UINT StreamNumber, IDirect3DVertexBuffer9 *pStreamData,
                                          UINT OffsetInBytes, UINT Stride) override {
    return pool.passes.command(performance::ObjectTotals::Stream, [&]() -> HRESULT {
        flush();
        return pool.bind(StreamNumber, pStreamData, OffsetInBytes, Stride, !escaped && ready());
    });
}
HRESULT STDMETHODCALLTYPE GetStreamSource(UINT StreamNumber, IDirect3DVertexBuffer9 **ppStreamData,
                                          UINT *pOffsetInBytes, UINT *pStride) override {
    flush();
    auto r = inner->GetStreamSource(StreamNumber, ppStreamData, pOffsetInBytes, pStride);
    if (SUCCEEDED(r))
        pool.recover(ppStreamData, pOffsetInBytes);
    return r;
}
HRESULT STDMETHODCALLTYPE SetStreamSourceFreq(UINT StreamNumber, UINT Setting) override {
    flush();
    return inner->SetStreamSourceFreq(StreamNumber, Setting);
}
HRESULT STDMETHODCALLTYPE GetStreamSourceFreq(UINT StreamNumber, UINT *pSetting) override {
    flush();
    return inner->GetStreamSourceFreq(StreamNumber, pSetting);
}
HRESULT STDMETHODCALLTYPE SetIndices(IDirect3DIndexBuffer9 *pIndexData) override {
    return pool.passes.command(performance::ObjectTotals::Stream, [&]() -> HRESULT {
        flush();
        return inner->SetIndices(pIndexData);
    });
}
HRESULT STDMETHODCALLTYPE GetIndices(IDirect3DIndexBuffer9 **ppIndexData) override {
    flush();
    return inner->GetIndices(ppIndexData);
}
HRESULT STDMETHODCALLTYPE CreatePixelShader(CONST DWORD *pFunction,
                                            IDirect3DPixelShader9 **ppShader) override {
    flush();
    return inner->CreatePixelShader(pFunction, ppShader);
}
HRESULT STDMETHODCALLTYPE SetPixelShader(IDirect3DPixelShader9 *pShader) override {
    return pool.passes.command(performance::ObjectTotals::Shader, [&]() -> HRESULT {
        flush();
        return inner->SetPixelShader(pShader);
    });
}
HRESULT STDMETHODCALLTYPE GetPixelShader(IDirect3DPixelShader9 **ppShader) override {
    flush();
    return inner->GetPixelShader(ppShader);
}
HRESULT STDMETHODCALLTYPE SetPixelShaderConstantF(UINT StartRegister, CONST float *pConstantData,
                                                  UINT Vector4fCount) override {
    return pool.passes.command(performance::ObjectTotals::Constants, [&]() -> HRESULT {
        flush();
        return inner->SetPixelShaderConstantF(StartRegister, pConstantData, Vector4fCount);
    });
}
HRESULT STDMETHODCALLTYPE GetPixelShaderConstantF(UINT StartRegister, float *pConstantData,
                                                  UINT Vector4fCount) override {
    flush();
    return inner->GetPixelShaderConstantF(StartRegister, pConstantData, Vector4fCount);
}
HRESULT STDMETHODCALLTYPE SetPixelShaderConstantI(UINT StartRegister, CONST int *pConstantData,
                                                  UINT Vector4iCount) override {
    flush();
    return inner->SetPixelShaderConstantI(StartRegister, pConstantData, Vector4iCount);
}
HRESULT STDMETHODCALLTYPE GetPixelShaderConstantI(UINT StartRegister, int *pConstantData,
                                                  UINT Vector4iCount) override {
    flush();
    return inner->GetPixelShaderConstantI(StartRegister, pConstantData, Vector4iCount);
}
HRESULT STDMETHODCALLTYPE SetPixelShaderConstantB(UINT StartRegister, CONST BOOL *pConstantData,
                                                  UINT BoolCount) override {
    flush();
    return inner->SetPixelShaderConstantB(StartRegister, pConstantData, BoolCount);
}
HRESULT STDMETHODCALLTYPE GetPixelShaderConstantB(UINT StartRegister, BOOL *pConstantData,
                                                  UINT BoolCount) override {
    flush();
    return inner->GetPixelShaderConstantB(StartRegister, pConstantData, BoolCount);
}
HRESULT STDMETHODCALLTYPE DrawRectPatch(UINT Handle, CONST float *pNumSegs,
                                        CONST D3DRECTPATCH_INFO *pRectPatchInfo) override {
    flush();
    return inner->DrawRectPatch(Handle, pNumSegs, pRectPatchInfo);
}
HRESULT STDMETHODCALLTYPE DrawTriPatch(UINT Handle, CONST float *pNumSegs,
                                       CONST D3DTRIPATCH_INFO *pTriPatchInfo) override {
    flush();
    return inner->DrawTriPatch(Handle, pNumSegs, pTriPatchInfo);
}
HRESULT STDMETHODCALLTYPE DeletePatch(UINT Handle) override {
    flush();
    return inner->DeletePatch(Handle);
}
HRESULT STDMETHODCALLTYPE CreateQuery(D3DQUERYTYPE Type, IDirect3DQuery9 **ppQuery) override {
    flush();
    return inner->CreateQuery(Type, ppQuery);
}
