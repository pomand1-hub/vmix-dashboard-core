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
#include <chrono>
#include <psapi.h>
#include <objbase.h>
#include <vector>
// Record module names and offsets for an invalid-parameter exception
// in the benchmark process, even during Qt/COM shutdown.
static LONG WINAPI traceInvalidParameter(EXCEPTION_POINTERS *ep) {
    if(ep->ExceptionRecord->ExceptionCode != 0xc000000d) return EXCEPTION_CONTINUE_SEARCH;
    void *frames[40]{};
    USHORT n=CaptureStackBackTrace(0,40,frames,nullptr);
    for(int i=0;i<n;i++) {
        HMODULE mod{};
        if(!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(frames[i]),&mod)) continue;
        char info[MAX_PATH]{};
        GetModuleFileNameA(mod,info,MAX_PATH);
        auto *stem=strrchr(info,'\\');
        fprintf(stderr,"TRACE %s + %llx\n",stem?stem+1:info,(uintptr_t)frames[i]-(uintptr_t)mod);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
using Steady=std::chrono::steady_clock;
static double ms(Steady::time_point t) { return std::chrono::duration<double,std::milli>(Steady::now()-t).count(); }
static double mem() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    if(!GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof(m))) std::exit(4);
    return m.PrivateUsage/1048576.;
}
static int shown(obs_source_t *src) {
    auto props=obs_source_properties(src);
    auto status=obs_properties_get(props,"status");
    std::string v=obs_property_description(status);
    obs_properties_destroy(props);
    auto pos=v.find_first_of("0123456789");
    return pos==std::string::npos ? -1 : atoi(v.c_str()+pos);
}
static void waitFor(obs_source_t *s,int page) {
    auto t=Steady::now();
    while (shown(s)!=page) {
        if(ms(t)>10000) {printf("BENCH timeout wanted %d got %d\n",page,shown(s)); std::exit(2);}
        QApplication::processEvents();
        Sleep(1);
    }
}
static void stats(int w,const char *name,std::vector<double> v) {
    std::sort(v.begin(),v.end());
    printf("BENCH %d %s n=%zu median=%.1f p95=%.1f max=%.1f ms\n",w,name,v.size(),
           (v[(v.size()-1)/2]+v[v.size()/2])/2,v[(size_t)ceil(.95*v.size())-1],v.back());
}

static int measure(int argc,char **argv)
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
    auto w=atoi(argv[1]);
    obs_video_info video{};
    video.graphics_module="libobs-d3d11.dll";
    video.base_width=video.output_width=1920;
    video.base_height=video.output_height=1080;
    video.output_format=VIDEO_FORMAT_RGBA;
    video.fps_num=30; video.fps_den=1;
    verify(obs_reset_video(&video)==OBS_VIDEO_SUCCESS,"Video initialized");
    std::vector<obs_source_t*> decks;
    auto *a=obs_scene_create("Program");
    program=a;
    auto *root=obs_scene_get_source(a);
    auto add=[&](int index) {
        char local[MAX_PATH]{};
        std::string name="Deck"+std::to_string(index);
        auto file=name+".pdf";
        if (!CopyFileA("bench.pdf",file.c_str(),FALSE)) std::exit(5);
        GetFullPathNameA(file.c_str(),MAX_PATH,local,nullptr);
        auto s=obs_data_create();
        obs_data_set_int(s,"width",w);
        obs_data_set_string(s,"path",local);
        obs_data_set_bool(s,"restart_on_activate",true);
        auto src=obs_source_create("pdf_stage_source",name.c_str(),s,nullptr);
        obs_data_release(s);
        if (!src) std::exit(6);
        decks.push_back(src);
        waitFor(src,1);
        if(index==1) obs_scene_add(a,src);
    };
    auto tap=[&](int key) {
        QKeyEvent down(QEvent::KeyPress,key,Qt::NoModifier);
        QKeyEvent up(QEvent::KeyRelease,key,Qt::NoModifier);
        QApplication::sendEvent(&scenes,&down);
        QApplication::sendEvent(&scenes,&up);
    };
    Sleep(500);
    double base=mem();
    add(1);
    auto *src=decks.front();
    obs_source_inc_active(root);
    Sleep(800);
    auto report=[&](const char* state) {
        double now=mem();
        printf("BENCH %d %s private=%.1f delta=%.1f MiB\n",w,state,now,now-base);
        fflush(stdout);
    };
    report("one-start");
    std::vector<double> paced,dispatch;
    for (int p=2;p<=26;p++) {
        Sleep(240+(p*11)%37);
        auto t=Steady::now();
        tap(Qt::Key_PageDown);
        dispatch.push_back(ms(t));
        waitFor(src,p);
        paced.push_back(ms(t));
    }
    stats(w,"dispatch",dispatch);
    stats(w,"forward",paced);
    Sleep(700);
    report("one-mid");
    std::vector<double> back;
    for(int p=25;p>=6;--p) {
        Sleep(240+(p*13)%33);
        auto t=Steady::now();
        tap(Qt::Key_PageUp);
        waitFor(src,p);
        back.push_back(ms(t));
    }
    stats(w,"backward",back);
    for(int r=0;r<4;r++) {
        for(int k=0;k<20;k++) tap(Qt::Key_PageDown);
        waitFor(src,26);
        for(int k=0;k<20;k++) tap(Qt::Key_PageUp);
        waitFor(src,6);
        Sleep(380);
    }
    report("after-bursts");
    obs_source_dec_active(root);
    Sleep(900);
    report("one-inactive");
    for(int i=2;i<=5;i++) add(i);
    Sleep(1000);
    report("five-inactive");
    for(int i=6;i<=10;i++) add(i);
    Sleep(1300);
    report("ten-inactive");
    obs_source_inc_active(root);
    waitFor(src,1);
    tap(Qt::Key_PageDown);
    waitFor(src,2);
    verify(scenes.currentRow()==6,"resume after 10 inactive decks");
    obs_source_dec_active(root);
    Sleep(800);
    program=nullptr;
    obs_source_remove(root);
    obs_scene_release(a);
    for (auto *deck:decks) {obs_source_remove(deck); obs_source_release(deck);}
    while (obs_wait_for_destroy_queue()) {}
    for(int i=0;i<100;i++) { app.processEvents(); Sleep(10); }
    report("released");
    container.close();
    app.processEvents();
    obs_shutdown();
    printf("BENCH %d shutdown complete\n",w);
    fflush(stdout);
    return 0;
}
int main(int argc,char **argv) {
    AddVectoredExceptionHandler(1,traceInvalidParameter);
    // A real desktop OBS host initializes COM before starting Qt.
    auto result=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int status=measure(argc,argv);
    puts("BENCH Qt shutdown complete");
    fflush(stdout);
    if (SUCCEEDED(result)) CoUninitialize();
    puts("BENCH COM shutdown complete");
    fflush(stdout);
    return status;
}
