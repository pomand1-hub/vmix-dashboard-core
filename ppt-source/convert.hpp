// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <objbase.h>
#include <filesystem>
#include <chrono>
#include <functional>
namespace stage {
namespace fs = std::filesystem;
struct Temp {
    fs::path dir;
    Temp() {
        GUID id{};
        if (FAILED(CoCreateGuid(&id))) throw std::runtime_error("GUID");
        wchar_t text[40]{};
        StringFromGUID2(id,text,40);
        dir = fs::temp_directory_path() / (std::wstring(L"PPT-Stage-") + text);
        if (!fs::create_directory(dir)) throw std::runtime_error("Temp folder");
    }
    ~Temp() { std::error_code ec; fs::remove_all(dir, ec); }
};
struct Failure { const char *why; };
inline void convert(const std::string& file, int engine, const Temp& tmp, const std::function<bool()>& cancel) {
    auto u = winrt::to_hstring(file);
    std::wstring input(u.c_str());
    if (input.find(L'"') != std::wstring::npos || !fs::path(input).is_absolute() || !fs::is_regular_file(input))
        throw Failure{"로컬 PPT 또는 PPTX 파일 경로를 확인하세요."};
    char *location = obs_module_file("PptStageConvert.exe");
    if (!location) throw Failure{"변환기가 없습니다. data 폴더도 함께 설치하세요."};
    std::wstring exe = fs::absolute(fs::path(winrt::to_hstring(location).c_str())).wstring();
    bfree(location);
    std::wstring args = L"\"" + exe + L"\" \"" + input + L"\" \"" + (tmp.dir/L"slides.pdf").wstring() + L"\" " + std::to_wstring(engine);
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,tmp.dir.c_str(),&si,&pi))
        throw Failure{"PptStageConvert.exe를 시작하지 못했습니다. data 폴더를 확인하세요."};
    CloseHandle(pi.hThread);
    auto start = GetTickCount64();
    DWORD code = 0;
    while (WaitForSingleObject(pi.hProcess,100) != WAIT_OBJECT_0) {
        if (cancel() || GetTickCount64() - start > 180000) {
            TerminateProcess(pi.hProcess, 15);
            WaitForSingleObject(pi.hProcess,1000);
            CloseHandle(pi.hProcess);
            throw Failure{"변환이 중단되었습니다. PowerPoint에 열린 대화 상자나 파일 암호를 확인하세요."};
        }
    }
    GetExitCodeProcess(pi.hProcess,&code);
    CloseHandle(pi.hProcess);
    if (code == 11) throw Failure{"선택한 변환기가 없습니다. 데스크톱 PowerPoint 또는 LibreOffice를 설치하세요."};
    if (code == 10) throw Failure{"PPT 또는 PPTX 파일을 선택하세요."};
    if (code) throw Failure{"슬라이드 변환 실패. 암호·보호된 보기·설치 상태를 확인하거나 다른 변환기를 선택하세요."};
}
}
