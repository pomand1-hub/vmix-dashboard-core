// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fpdfview.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace deck {
struct Frame {
    unsigned width{}, height{};
    std::vector<uint8_t> pixels;
};
inline std::wstring wide(const std::string &s) {
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),(int)s.size(),nullptr,0);
    if (n<=0) throw std::runtime_error("UTF-8 path");
    std::wstring w(n,0);
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),(int)s.size(),w.data(),n);
    return w;
}
// A private library instance. All access, including destruction, is serialized.
struct Engine {
    HMODULE module{};
    std::mutex mutex;
#define API(name) decltype(&::name) name = nullptr
    API(FPDF_InitLibrary);
    API(FPDF_DestroyLibrary);
    API(FPDF_LoadMemDocument64);
    API(FPDF_GetPageCount);
    API(FPDF_CloseDocument);
    API(FPDF_LoadPage);
    API(FPDF_ClosePage);
    API(FPDF_GetPageWidthF);
    API(FPDF_GetPageHeightF);
    API(FPDFBitmap_CreateEx);
    API(FPDFBitmap_Destroy);
    API(FPDFBitmap_FillRect);
    API(FPDF_RenderPageBitmap);
#undef API
    bool init(const std::wstring &path) {
        module=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) return false;
#define BIND(name) if (!(name=reinterpret_cast<decltype(name)>(GetProcAddress(module,#name)))) { FreeLibrary(module); module=nullptr; return false; }
        BIND(FPDF_InitLibrary)
        BIND(FPDF_DestroyLibrary)
        BIND(FPDF_LoadMemDocument64)
        BIND(FPDF_GetPageCount)
        BIND(FPDF_CloseDocument)
        BIND(FPDF_LoadPage)
        BIND(FPDF_ClosePage)
        BIND(FPDF_GetPageWidthF)
        BIND(FPDF_GetPageHeightF)
        BIND(FPDFBitmap_CreateEx)
        BIND(FPDFBitmap_Destroy)
        BIND(FPDFBitmap_FillRect)
        BIND(FPDF_RenderPageBitmap)
#undef BIND
        FPDF_InitLibrary();
        return true;
    }
    void stop() {
        std::lock_guard lock(mutex);
        if (!module) return;
        FPDF_DestroyLibrary();
        FreeLibrary(module);
        module=nullptr;
    }
};
inline Engine engine;
struct Document {
    void *view=nullptr;
    FPDF_DOCUMENT handle=nullptr;
    int count=0;
    ~Document() {
        if (handle) {
            std::lock_guard lock(engine.mutex);
            engine.FPDF_CloseDocument(handle);
        }
        if (view) UnmapViewOfFile(view);
    }
};
using PdfDocument=std::unique_ptr<Document>;
inline PdfDocument open(const std::string &path) {
    auto doc=std::make_unique<Document>();
    HANDLE file=CreateFileW(wide(path).c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
                            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) throw std::runtime_error("PDF open");
    LARGE_INTEGER size{};
    HANDLE map=nullptr;
    if (GetFileSizeEx(file,&size) && size.QuadPart>0)
        map=CreateFileMappingW(file,nullptr,PAGE_READONLY,0,0,nullptr);
    CloseHandle(file);
    if (!map) throw std::runtime_error("PDF mapping");
    doc->view=MapViewOfFile(map,FILE_MAP_READ,0,0,0);
    CloseHandle(map);
    if (!doc->view) throw std::runtime_error("PDF read");
    {
        std::lock_guard lock(engine.mutex);
        doc->handle=engine.FPDF_LoadMemDocument64(doc->view,(size_t)size.QuadPart,nullptr);
        if (doc->handle) doc->count=engine.FPDF_GetPageCount(doc->handle);
    }
    if (!doc->count) throw std::runtime_error("Empty or protected PDF");
    return doc;
}
inline Frame render(const PdfDocument &doc,int pageNo,unsigned width) {
    unsigned height=width*9/16;
    Frame out{width,height,std::vector<uint8_t>(4ull*width*height,0)};
    std::lock_guard lock(engine.mutex);
    auto page=engine.FPDF_LoadPage(doc->handle,pageNo-1);
    if (!page) throw std::runtime_error("Page load");
    auto pw=engine.FPDF_GetPageWidthF(page), ph=engine.FPDF_GetPageHeightF(page);
    if (!(pw>0 && ph>0) || !std::isfinite(pw) || !std::isfinite(ph)) {
        engine.FPDF_ClosePage(page);
        throw std::runtime_error("Invalid page size");
    }
    double scale=std::min(width/double(pw),height/double(ph));
    auto w=std::clamp((unsigned)std::lround(pw*scale),1u,width);
    auto h=std::clamp((unsigned)std::lround(ph*scale),1u,height);
    auto bmp=engine.FPDFBitmap_CreateEx(width,height,FPDFBitmap_BGRA,out.pixels.data(),width*4);
    if (!bmp) {engine.FPDF_ClosePage(page); throw std::runtime_error("Bitmap");}
    auto x=(width-w)/2, y=(height-h)/2;
    engine.FPDFBitmap_FillRect(bmp,x,y,w,h,0xffffffff);
    engine.FPDF_RenderPageBitmap(bmp,page,x,y,w,h,0,FPDF_ANNOT);
    engine.FPDFBitmap_Destroy(bmp);
    engine.FPDF_ClosePage(page);
    return out;
}
}
