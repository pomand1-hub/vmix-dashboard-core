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
int main()
{
    char path[MAX_PATH]{};
    GetFullPathNameA("test.pdf", MAX_PATH, path, nullptr);
    if (!obs_startup("en-US", nullptr, nullptr)) return 1;
    verify(obs_get_version() == LIBOBS_API_VER, "libobs 33.0.3");
    obs_module_t *m = nullptr;
    verify(obs_open_module(&m, "./pdf-stage.dll", ".") == MODULE_SUCCESS && obs_init_module(m), "DLL loaded");
    verify(obs_source_get_display_name("pdf_stage_source") != nullptr, "registered as source");
    auto settings = obs_data_create();
    obs_data_set_string(settings, "path", path);
    auto src = obs_source_create("pdf_stage_source", "slides", settings, nullptr);
    verify(src != nullptr, "created source");
    bool ready = false;
    for (int i = 0; i < 200 && !ready; i++) {
        auto props = obs_source_properties(src);
        auto status = obs_properties_get(props, "status");
        if (status) {
            std::string text = obs_property_description(status);
            ready = text.find("/  3") != std::string::npos;
            if (i == 199) puts(text.c_str());
        }
        obs_properties_destroy(props);
        if (!ready) Sleep(50);
    }
    verify(ready, "PDF opened by plugin worker");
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
                auto doc = deck::open(path);
                for (int p = 1; p <= 3; p++) {
                    auto f = deck::render(doc,p,p == 1 ? 1280 : p == 2 ? 1920 : 3840);
                    size_t mid = (f.width*f.height/2 + f.width/2)*4;
                    verify(f.pixels[mid+3-p] > 235 && f.pixels[mid + (4-p)%3] < 20, "page pixel colour");
                    verify(f.pixels[3] == (p == 2 ? 0 : 255), "orientation and transparent padding");
                }
            }
            winrt::uninit_apartment();
        } catch (...) { verify(false, "rendering"); }
    });
    test.join();
}
