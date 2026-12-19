#include "screenshot.hpp"
#include <wincodec.h>
#include <cstdio>
#include <cstring>

namespace flycam::screenshot {
std::wstring directory() {
    std::wstring path(32768,L'\0');
    const DWORD n=GetModuleFileNameW(nullptr,path.data(),DWORD(path.size()));
    if(!n || n>=path.size())return {};
    path.resize(n);
    const auto slash=path.find_last_of(L"\\/");
    return slash==std::wstring::npos?std::wstring{}:path.substr(0,slash+1)+L"Capture";
}
namespace {
struct Apartment {
    HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~Apartment(){if(SUCCEEDED(hr))CoUninitialize();}
};
struct Locked {
    IDirect3DSurface9 *surface;
    D3DLOCKED_RECT rect{};
    bool ok;
    explicit Locked(IDirect3DSurface9 *p):surface(p),ok(SUCCEEDED(p->LockRect(&rect,nullptr,D3DLOCK_READONLY))){}
    ~Locked(){if(ok)surface->UnlockRect();}
};
bool encode(IDirect3DDevice9 *device,IStream *stream) {
    Com<IDirect3DSurface9> back,resolved,cpu;
    D3DSURFACE_DESC info{};
    if(!device || FAILED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.out())) ||
       FAILED(back->GetDesc(&info)))return false;
    const bool wide=info.Format==D3DFMT_X8R8G8B8 || info.Format==D3DFMT_A8R8G8B8;
    const bool rgb565=info.Format==D3DFMT_R5G6B5;
    if(!wide && !rgb565 && info.Format!=D3DFMT_X1R5G5B5 && info.Format!=D3DFMT_A1R5G5B5)return false;
    if(info.MultiSampleType!=D3DMULTISAMPLE_NONE) {
        if(FAILED(device->CreateRenderTarget(info.Width,info.Height,info.Format,D3DMULTISAMPLE_NONE,0,
                                           FALSE,resolved.out(),nullptr)) ||
           FAILED(device->StretchRect(back,nullptr,resolved,nullptr,D3DTEXF_NONE)))return false;
    }
    if(FAILED(device->CreateOffscreenPlainSurface(info.Width,info.Height,info.Format,D3DPOOL_SYSTEMMEM,cpu.out(),nullptr)) ||
       FAILED(device->GetRenderTargetData(resolved.p?resolved.p:back.p,cpu)))return false;
    Locked locked(cpu);
    if(!locked.ok || locked.rect.Pitch<=0 || UINT(locked.rect.Pitch)<info.Width*(wide?4:2))return false;
    Com<IWICImagingFactory> factory;
    Com<IWICBitmapEncoder> encoder;
    Com<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format=GUID_WICPixelFormat24bppBGR;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(factory.out()))) ||
       FAILED(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,encoder.out())) ||
       FAILED(encoder->Initialize(stream,WICBitmapEncoderNoCache)) ||
       FAILED(encoder->CreateNewFrame(frame.out(),nullptr)) || FAILED(frame->Initialize(nullptr)) ||
       FAILED(frame->SetSize(info.Width,info.Height)) || FAILED(frame->SetPixelFormat(&format)) ||
       format!=GUID_WICPixelFormat24bppBGR)return false;
    std::vector<BYTE> row(size_t(info.Width)*3);
    for(UINT y=0;y<info.Height;++y) {
        const auto *source=static_cast<const BYTE *>(locked.rect.pBits)+size_t(y)*locked.rect.Pitch;
        for(UINT x=0;x<info.Width;++x) {
            if(wide)std::copy_n(source+x*4,3,row.data()+x*3);
            else {
                WORD pixel=0;std::memcpy(&pixel,source+x*2,2);
                row[x*3]=BYTE((pixel&31)*255/31);
                row[x*3+1]=BYTE(((pixel>>5)&(rgb565?63:31))*255/(rgb565?63:31));
                row[x*3+2]=BYTE(((pixel>>(rgb565?11:10))&31)*255/31);
            }
        }
        if(FAILED(frame->WritePixels(1,UINT(row.size()),UINT(row.size()),row.data())))return false;
    }
    return SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}
}
bool save(IDirect3DDevice9 *device,const std::wstring &folder,std::wstring &path) noexcept {
    path.clear();
    try {
        Apartment apartment;
        if(folder.empty() || (FAILED(apartment.hr)&&apartment.hr!=RPC_E_CHANGED_MODE))return false;
        Com<IStream> stream;
        if(FAILED(CreateStreamOnHGlobal(nullptr,TRUE,stream.out())) || !encode(device,stream))return false;
        if(!CreateDirectoryW(folder.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS)return false;
        SYSTEMTIME time{};GetLocalTime(&time);
        wchar_t name[128];
        HANDLE file=INVALID_HANDLE_VALUE;
        std::wstring target;
        for(unsigned suffix=0;suffix<1000;++suffix) {
            std::swprintf(name,std::size(name),L"\\FlyCam_%04u%02u%02u_%02u%02u%02u_%03u_%03u.png",
                time.wYear,time.wMonth,time.wDay,time.wHour,time.wMinute,time.wSecond,time.wMilliseconds,suffix);
            target=folder+name;
            file=CreateFileW(target.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(file!=INVALID_HANDLE_VALUE)break;
            if(GetLastError()!=ERROR_FILE_EXISTS && GetLastError()!=ERROR_ALREADY_EXISTS)return false;
        }
        if(file==INVALID_HANDLE_VALUE)return false;
        LARGE_INTEGER start{};
        bool ok=SUCCEEDED(stream->Seek(start,STREAM_SEEK_SET,nullptr));
        BYTE buffer[65536];
        while(ok) {
            ULONG read=0;DWORD written=0;
            if(FAILED(stream->Read(buffer,sizeof(buffer),&read))){ok=false;break;}
            if(!read)break;
            ok=WriteFile(file,buffer,read,&written,nullptr) && written==read;
        }
        if(!CloseHandle(file))ok=false;
        if(!ok){DeleteFileW(target.c_str());return false;}
        path=std::move(target);
        return true;
    } catch(...) {return false;}
}
}
