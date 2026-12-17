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
    // libobs can only drain deferred destruction with both media loops running.
    obs_audio_info audio{48000, SPEAKERS_STEREO};
    verify(obs_reset_audio(&audio),"audio engine available for clean shutdown");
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
    auto *restart = obs_properties_get(props,"restart_on_activate");
    verify(restart && obs_property_get_type(restart)==OBS_PROPERTY_BOOL,"restart checkbox in PDF properties");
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
    auto edge=[&](int key, QWidget *target) {
        QKeyEvent down(QEvent::KeyPress,key,Qt::NoModifier);
        QKeyEvent held(QEvent::KeyPress,key,Qt::NoModifier,QString(),true);
        QKeyEvent up(QEvent::KeyRelease,key,Qt::NoModifier);
        QApplication::sendEvent(target,&down);
        QApplication::sendEvent(target,&held);
        QApplication::sendEvent(target,&up);
    };
    auto tap=[&](int key) {
        edge(key,&scenes);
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
    obs_video_info video{};
    video.graphics_module = "libobs-d3d11.dll";
    video.fps_num = 30; video.fps_den = 1;
    video.base_width = video.output_width = 640;
    video.base_height = video.output_height = 360;
    video.output_format = VIDEO_FORMAT_RGBA;
    video.colorspace = VIDEO_CS_DEFAULT;
    video.range = VIDEO_RANGE_DEFAULT;
    verify(obs_reset_video(&video) == OBS_VIDEO_SUCCESS,"OBS video loop started");
    auto frames = [] {
        auto before = obs_get_total_frames();
        for (int i=0; i<400 && obs_get_total_frames()-before<5; ++i) Sleep(10);
        verify(obs_get_total_frames()-before>=5,"OBS video ticks");
    };
    auto option = [&](bool enabled) {
        auto *config = obs_data_create();
        obs_data_set_bool(config,"restart_on_activate",enabled);
        obs_source_update(src,config);
        obs_data_release(config);
        frames();
    };
    auto *sceneA=obs_scene_get_source(a);
    obs_source_inc_active(sceneA);
    frames();
    verify(current()==3,"existing deck resumes by default");
    option(true);
    verify(current()==3,"enabling during presentation does not rewind");
    obs_source_dec_active(sceneA);
    frames();
    obs_source_inc_showing(sceneA);
    frames();
    verify(current()==3,"preview alone keeps position");
    obs_source_inc_active(sceneA);
    frames();
    verify(current()==1,"program activation rewinds to page one");
    auto *liveProps=obs_source_properties(src);
    auto *liveStatus=obs_properties_get(liveProps,"status");
    verify(std::string(obs_property_description(liveStatus)).find("1  /  3")!=std::string::npos,
           "page one uploaded to display texture");
    obs_properties_destroy(liveProps);
    obs_source_dec_showing(sceneA);
    program=a;
    tap(Qt::Key_PageDown);
    frames();
    verify(current()==2,"presenter advances while active");
    obs_source_dec_active(sceneA);
    frames();
    obs_source_inc_active(sceneA);
    frames();
    verify(current()==1,"second activation also rewinds");
    auto display = [&](int number) {
        auto start=GetTickCount64();
        for (;;) {
            auto *pr=obs_source_properties(src);
            std::string label=obs_property_description(obs_properties_get(pr,"status"));
            obs_properties_destroy(pr);
            if(label.find(std::to_string(number)+"  /  3")!=std::string::npos) break;
            if(GetTickCount64()-start>3000) return false;
            Sleep(2);
        }
        std::printf("Display page %d in %llu ms\n",number,GetTickCount64()-start);
        return true;
    };
    edge(Qt::Key_PageDown,&scenes);
    edge(Qt::Key_PageDown,&scenes);
    verify(current()==3 && display(3),"two separate taps without waiting reach page 3");
    edge(Qt::Key_PageUp,&container);
    edge(Qt::Key_PageUp,&container);
    verify(current()==1 && display(1),"main window reverse taps reach page 1");
    int errors=0;
    for (int i=0; i<20; ++i) {
        for (int k : {Qt::Key_PageDown, Qt::Key_PageUp}) {
            edge(k,&scenes);
            if(current()!=(k==Qt::Key_PageDown?2:1)) ++errors;
        }
    }
    app.processEvents();
    verify(!errors && current()==1 && second()==1 && scenes.currentRow()==6,"40 press/release pairs with held repeats, no dropped or duplicate steps");
    edge(Qt::Key_PageDown,&scenes);
    verify(current()==2 && display(2),"cached next page shown after burst");
    obs_source_dec_active(sceneA);
    frames();
    obs_source_inc_active(sceneA);
    edge(Qt::Key_PageDown,&scenes);
    frames();
    verify(current()==2 && display(2),"tap at activation survives first-page reset");
    edge(Qt::Key_PageUp,&scenes);
    verify(current()==1 && display(1),"return after activation");
    edge(Qt::Key_PageDown,&scenes);
    verify(display(2),"page 2 before idle");
    obs_source_dec_active(sceneA);
    Sleep(1150);
    obs_source_inc_showing(sceneA);
    frames();
    verify(current()==2 && display(2),"preview retains page after idle");
    obs_source_inc_active(sceneA);
    obs_source_dec_showing(sceneA);
    frames();
    verify(current()==1 && display(1),"restart after cache release");
    option(false);
    tap(Qt::Key_PageDown);
    obs_source_dec_active(sceneA);
    Sleep(1150);
    obs_source_inc_active(sceneA);
    frames();
    verify(current()==2 && display(2),"unchecking preserves last page after idle");
    edge(Qt::Key_PageDown,&scenes);
    verify(current()==3 && display(3),"next page after idle");
    edge(Qt::Key_PageUp,&scenes);
    verify(current()==2 && display(2),"previous page after idle");
    obs_source_dec_active(sceneA);
    program=nullptr;
    // The main canvas retains public scenes. Detach them before releasing
    // our references so their children are released before obs_shutdown.
    for (auto *scene : {a,b,empty}) obs_source_remove(obs_scene_get_source(scene));
    obs_scene_release(a); obs_scene_release(b); obs_scene_release(empty);
    obs_source_release(other);
    obs_source_release(src);
    obs_data_release(settings);
    while (obs_wait_for_destroy_queue()) {}
    obs_shutdown();
    std::thread test([&] {
        try {
            wchar_t enginePath[MAX_PATH]{}; GetFullPathNameW(L"pdf-stage-engine.dll",MAX_PATH,enginePath,nullptr);
            verify(deck::engine.init(enginePath),"standalone renderer");
            {
                auto doc = deck::open(path);
                for (int p = 1; p <= 3; p++) {
                    auto f = deck::render(doc,p,p == 1 ? 1280 : p == 2 ? 1920 : 3840);
                    size_t mid = (f.width*f.height/2 + f.width/2)*4;
                    verify(f.pixels[mid+3-p] > 235 && f.pixels[mid + (4-p)%3] < 20, "page pixel colour");
                    verify(f.pixels[3] == (p == 2 ? 0 : 255), "orientation and transparent padding");
                }
            }
            deck::engine.stop();
        } catch (...) { verify(false, "rendering"); }
    });
    test.join();
}
