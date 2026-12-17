// SPDX-License-Identifier: GPL-2.0-or-later
#include "renderer.hpp"
#include <obs-module.h>
#include <cstdio>
#include <thread>
#include <QApplication>
#include <QListWidget>
#include <QKeyEvent>
#include <obs-frontend-api.h>
#include "test_frontend.hpp"
static obs_scene_t *program = nullptr;
static QWidget *window = nullptr;
struct TestUI : obs_frontend_callbacks {
    void *obs_frontend_get_main_window() override { return window; }
    obs_source_t *obs_frontend_get_current_scene() override {
        return program ? obs_source_get_ref(obs_scene_get_source(program)) : nullptr;
    }
};

static void verify(bool ok, const char *message) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
    std::printf("PASS: %s\n", message);
    std::fflush(stdout);
}
int main(int argc,char **argv)
{
    QApplication app(argc,argv);
    QWidget container;
    window = &container;
    QListWidget scenes(&container);
    scenes.setObjectName("scenes");
    for (int i=0; i<20; ++i) scenes.addItem(QString::number(i));
    scenes.setCurrentRow(6);
    container.show();
    app.processEvents();
    char path[MAX_PATH]{};
    GetFullPathNameA("test.pdf", MAX_PATH, path, nullptr);
    if (!obs_startup("en-US", nullptr, nullptr)) return 1;
    verify(obs_get_version() >= LIBOBS_API_VER, "libobs 32.2.2 or 33.0.3");
    obs_frontend_set_callbacks_internal(new TestUI);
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
    auto *independent = obs_data_create();
    obs_data_set_string(independent,"path",path);
    auto *other = obs_source_create("pdf_stage_source","slides B",independent,nullptr);
    obs_data_release(independent);
    verify(other!=nullptr,"second source");
    for(int i=0; i<200; ++i) {
        auto *pr=obs_source_properties(other);
        std::string v=obs_property_description(obs_properties_get(pr,"status"));
        obs_properties_destroy(pr);
        if(v.find("/  3")!=std::string::npos) break;
        Sleep(50);
    }
    auto second = [&] {
        obs_source_save(other);
        auto *data=obs_source_get_settings(other);
        auto p=obs_data_get_int(data,"resume");
        obs_data_release(data);
        return p;
    };
    auto *a=obs_scene_create("A"), *b=obs_scene_create("B"), *empty=obs_scene_create("camera");
    obs_scene_add(a,src);
    obs_scene_add(b,other);
    auto tap=[&](int key) {
        QKeyEvent down(QEvent::KeyPress,key,Qt::NoModifier);
        QKeyEvent held(QEvent::KeyPress,key,Qt::NoModifier,QString(),true);
        QKeyEvent up(QEvent::KeyRelease,key,Qt::NoModifier);
        QApplication::sendEvent(&scenes,&down);
        QApplication::sendEvent(&scenes,&held);
        QApplication::sendEvent(&scenes,&up);
        app.processEvents();
        Sleep(90);
        app.processEvents();
        std::printf("pages A=%lld B=%lld\n",(long long)current(),(long long)second());
        verify(scenes.currentRow()==6,"scene list selection unchanged");
    };
    program=a;
    verify(current()==3 && second()==1,"independent A and B initial pages");
    tap(Qt::Key_PageDown);
    verify(current()==3 && second()==1,"last page stays; B untouched");
    tap(Qt::Key_PageUp);
    verify(current()==2 && second()==1,"PageUp only controls program A");
    program=b;
    tap(Qt::Key_PageDown);
    verify(current()==2 && second()==2,"switch to B, no duplicate from held key");
    auto *top=obs_scene_add(b,src);
    tap(Qt::Key_PageDown);
    verify(current()==3 && second()==2,"top layer only");
    obs_sceneitem_set_visible(top,false);
    tap(Qt::Key_PageUp);
    verify(current()==3 && second()==1,"hidden PDF ignored");
    program=empty;
    tap(Qt::Key_PageUp);
    verify(current()==3 && second()==1,"camera scene ignores presenter");
    program=nullptr;
    obs_scene_release(a); obs_scene_release(b); obs_scene_release(empty);
    obs_source_release(other);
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
