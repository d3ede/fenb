#pragma once
#include "common.hpp"
#include "flight.hpp"
#include <array>
#include <chrono>
#include <commctrl.h>

struct Runtime {
    using Clock=std::chrono::steady_clock;
    IDirect3DDevice9 *device;
    HWND window=nullptr;
    bool active=false,world=false,hud=false,swallowC=false;
    POINT cursor{};
    HCURSOR arrow=nullptr;
    flycam::Flight flight;
    std::array<bool,256> held{};
    int wheelDelta=0;
    bool ctrlWheel=false;
    Clock::time_point descendAfter{};
    Clock::time_point last{},until{};
    wchar_t caption[128]{},uploaded[128]{};
    Com<IDirect3DTexture9> text;
    Com<IDirect3DSurface9> capture;
    D3DMATRIX originalProjection{},adjusted{};
    bool changedProjection=false,validCapture=false;
    explicit Runtime(IDirect3DDevice9 *d):device(d){}
    ~Runtime();
    void stop();
    bool start();
    void show();
    void restore();
    void drawText();
    void present(IDirect3DSwapChain9 *chain);
    bool hideDraw(bool up,bool indexed);
    const D3DMATRIX *transform(D3DTRANSFORMSTATETYPE,const D3DMATRIX *,D3DMATRIX &);
    static LRESULT CALLBACK input(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
};
