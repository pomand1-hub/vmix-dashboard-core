// SPDX-License-Identifier: GPL-2.0-or-later
#include "renderer.hpp"
#include <obs-module.h>
#include <cstdio>
#include <thread>

static void verify(bool ok, const char *message) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
    std::printf("PASS: %s\n", message);
    std::fflush(stdout);
}
int main(int argc, char **argv)
{
    char path[MAX_PATH]{};
    wchar_t name[MAX_PATH]{};
    GetFullPathNameW(argc > 1 ? L"발표 예제.ppt" : L"발표 예제.pptx", MAX_PATH, name, nullptr);
    auto utf = winrt::to_string(name);
    strcpy_s(path,utf.c_str());
    if (!obs_startup("en-US", nullptr, nullptr)) return 1;
    verify(obs_get_version() >= LIBOBS_API_VER, "libobs 32.2.2 or newer");
    obs_module_t *m = nullptr;
    verify(obs_open_module(&m, "./ppt-stage.dll", "./data") == MODULE_SUCCESS && obs_init_module(m), "DLL loaded");
    verify(obs_source_get_display_name("ppt_stage_source") != nullptr, "registered as source");
    const char *id, *base;
    bool listed = false;
    for (size_t i = 0; obs_enum_input_types2(i, &id, &base); ++i)
        if (std::string(id) == "ppt_stage_source") listed = true;
    verify(listed,"source available in OBS input list");
    auto settings = obs_data_create();
    obs_data_set_string(settings, "path", path);
    obs_data_set_int(settings, "engine", 2);
    auto src = obs_source_create("ppt_stage_source", "slides", settings, nullptr);
    verify(src != nullptr, "created source");
    bool ready = false;
    for (int i = 0; i < 1800 && !ready; i++) {
        auto props = obs_source_properties(src);
        auto status = obs_properties_get(props, "status");
        if (status) {
            std::string text = obs_property_description(status);
            ready = text.find("/  3") != std::string::npos;
            if (i == 1799) puts(text.c_str());
        }
        obs_properties_destroy(props);
        if (!ready) Sleep(50);
    }
    verify(ready, "PPT imported by plugin worker");
    auto props = obs_source_properties(src);
    auto current = [&] {
        obs_source_save(src);
        auto s = obs_source_get_settings(src);
        auto n = obs_data_get_int(s, "resume");
        obs_data_release(s);
        return n;
    };
    auto press = [&](const char *name) {
        auto button = obs_properties_get(props, name);
        verify(button != nullptr, name);
        obs_property_button_clicked(button, src);
    };
    press("prev"); verify(current() == 1, "first bound");
    press("next"); verify(current() == 2, "next page");
    press("last"); press("next"); verify(current() == 3, "last bound");
    press("first"); verify(current() == 1, "return to first");
    auto s = obs_source_get_settings(src);
    obs_data_set_int(s, "destination", 3);
    obs_data_release(s);
    press("jump"); verify(current() == 3, "jump to 3");
    obs_mouse_event e{};
    e.x = 200;
    obs_source_send_mouse_click(src, &e, MOUSE_LEFT, false, 1);
    verify(current() == 2, "interact previous");
    e.x = 1220;
    obs_source_send_mouse_click(src, &e, MOUSE_LEFT, false, 1);
    verify(current() == 3, "interact next");
    obs_properties_destroy(props);
    obs_source_release(src);
    obs_data_release(settings);
    obs_wait_for_destroy_queue();
    obs_shutdown();
    std::thread test([&] {
        try {
            winrt::init_apartment();
            {
                wchar_t renamed[MAX_PATH]{};
                GetFullPathNameW(L"slides.pdf",MAX_PATH,renamed,nullptr);
                auto doc = deck::open(winrt::to_string(renamed));
                for (int p = 1; p <= 3; p++) {
                    auto f = deck::render(doc,p,p == 1 ? 1280 : p == 2 ? 1920 : 3840);
                    size_t mid = (f.width*f.height/2 + f.width/2)*4;
                    verify(f.pixels[mid+3-p] > 235 && f.pixels[mid + (4-p)%3] < 20, "page pixel colour");
                    
                }
            }
            winrt::uninit_apartment();
        } catch (...) { verify(false, "rendering"); }
    });
    test.join();
}
