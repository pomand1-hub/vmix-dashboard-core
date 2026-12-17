// SPDX-License-Identifier: GPL-2.0-or-later
#include "renderer.hpp"
#include <obs-module.h>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <memory>
#include <map>
#include <mutex>
#include <thread>

#include "presenter.hpp"
OBS_DECLARE_MODULE()

namespace {
enum class Action { Prev, Next, First, Last, Reload, Jump };
struct Deck {
    obs_source_t *source;
    std::mutex mu;
    std::condition_variable cv;
    bool done = false, refresh = false;
    bool restartOnActivate = false;
    std::atomic<bool> waitingForStart{false};
    bool inProgram = false, earlyPress = false;
    bool visible = false, parked = false;
    int direction = 1;
    using Frame = std::shared_ptr<deck::Frame>;
    // Guarded by mu. Retain a small sliding window, never the entire document.
    std::map<int,Frame> cache;
    uint64_t revision = 0, fileVersion = 0, uploadedVersion = 0;
    std::string path, error;
    unsigned width = 1920;
    int page = 1, count = 0, shown = 0;
    Frame pending;
    gs_texture_t *texture = nullptr;
    std::atomic<unsigned> outputWidth{1920};
    std::thread worker;

    explicit Deck(obs_source_t *s) : source(s), worker([this] { run(); }) { ++presenter::decks; }
    ~Deck() {
        --presenter::decks;
        {
            std::lock_guard lock(mu);
            done = true;
            cv.notify_one();
        }
        worker.join();
        if (texture) {
            obs_enter_graphics();
            gs_texture_destroy(texture);
            obs_leave_graphics();
        }
    }

    void request() {
        ++revision;
        parked = false;
        auto hit = cache.find(page);
        pending = hit == cache.end() ? nullptr : hit->second;
        if (pending) refresh = true;
        error.clear();
        cv.notify_one();
    }
    void visibility(bool show) {
        std::lock_guard lock(mu);
        visible = show;
        if (show && !path.empty()) {
            // Reopen and prepare neighbours without uploading the same image again.
            parked = false;
            ++revision;
        }
        cv.notify_one();
    }

    void configure(obs_data_t *settings, bool initial) {
        std::string file = obs_data_get_string(settings, "path");
        std::replace(file.begin(), file.end(), '/', '\\');
        auto resolution = obs_data_get_int(settings, "width");
        unsigned w = resolution == 3840 ? 3840 : (resolution == 1280 ? 1280 : 1920);
        std::lock_guard lock(mu);
        const bool restart = obs_data_get_bool(settings, "restart_on_activate");
        const bool preload = restart && !restartOnActivate;
        restartOnActivate = restart;
        if (file != path || w != width) cache.clear();
        if (!restart && page > 2) cache.erase(1);
        if (!initial && file == path && w == width && !preload) return;
        if (initial || path != file) {
            path = file;
            direction = 1;
            count = 0;
            shown = 0;
            ++fileVersion;
            page = initial ? (int)std::clamp<long long>(obs_data_get_int(settings, "resume"), 1, 1000000) : 1;
        }
        width = w;
        request();
    }

    // Called by OBS on entry into the main view, before this frame's video_tick.
    // Activation may precede the initial page count, so do not use change().
    void activate() {
        std::lock_guard lock(mu);
        inProgram = true;
        if (earlyPress) { earlyPress = false; return; }
        if (!restartOnActivate || path.empty()) return;
        if (page == 1 && shown == 1 && error.empty()) return;
        page = 1;
        direction = 1;
        waitingForStart = true;
        request();
    }
    void deactivate() {
        std::lock_guard lock(mu);
        inProgram = earlyPress = false;
        cv.notify_one();
    }
    void change(Action action, int number = 1, bool presenterKey = false) {
        std::lock_guard lock(mu);
        if (path.empty()) return;
        if (action == Action::Reload) {
            cache.clear();
            ++fileVersion;
        } else {
            // Main-view references change before OBS delivers activate on the
            // next video tick. Don't overwrite a presenter tap in that window.
            bool reset = presenterKey && restartOnActivate && !inProgram &&
                         !earlyPress && obs_source_active(source);
            if (reset) {
                earlyPress = true;
                waitingForStart = true;
            }
            int n = reset ? 1 : page;
            switch (action) {
            case Action::First: n = 1; break;
            case Action::Last: n = count ? count : 1000000; break;
            case Action::Prev: --n; break;
            case Action::Next: ++n; break;
            case Action::Jump: n = number; break;
            default: return;
            }
            n = std::clamp(n, 1, count ? count : 1000000);
            if (!reset && n == page && error.empty()) return;
            direction = reset || n > page ? 1 : -1;
            page = n;
        }
        request();
    }

    void trim() {
        for (auto it=cache.begin(); it!=cache.end();) {
            const int index = it->first;
            if ((index == 1 && restartOnActivate) || std::abs(index-page) <= 1) ++it;
            else it = cache.erase(it);
        }
    }

    // A cache hit is published by request() on the key edge. The worker
    // never has to finish another speculative render before displaying it.
    void loop() {
        uint64_t processed = 0, opened = 0;
        deck::PdfDocument doc{nullptr};
        for (;;) {
            std::unique_lock lock(mu);
            auto work = [&] { return done || processed != revision; };
            if (!work() && !visible && !inProgram && !parked && opened) {
                // Keep only the current GPU texture and an optional restart
                // image. Closing the mapped document here releases its caches.
                if (!cv.wait_for(lock,std::chrono::milliseconds(650),
                        [&] { return work() || visible || inProgram; })) {
                    for (auto it=cache.begin(); it!=cache.end();) {
                        if (restartOnActivate && page!=1 && it->first==1) ++it;
                        else it=cache.erase(it);
                    }
                    parked = true;
                    opened = 0;
                    lock.unlock();
                    doc = nullptr;
                    continue;
                }
            }
            cv.wait(lock, [&] { return work() || (!visible && !inProgram && !parked && opened); });
            if (done) return;
            if (processed == revision) continue;
            processed = revision;
            auto file = path;
            auto ver = fileVersion;
            auto w = width;
            int p = page;
            trim();
            lock.unlock();
            try {
                if (ver != opened) {
                    doc = nullptr;
                    if (!file.empty()) doc = deck::open(file);
                    opened = ver;
                }
                int total = doc ? static_cast<int>(doc->count) : 0;
                lock.lock();
                if (done) return;
                if (processed != revision) continue;
                p = std::clamp(p,1,std::max(1,total));
                page = p;
                count = total;
                if (!total) {
                    pending = std::make_shared<deck::Frame>();
                    refresh = true;
                    continue;
                }
                bool active = inProgram || visible;
                // Previous page is normally already cached. Preload the
                // other neighbor only when this deck is in program.
                int targets[] = {p, active ? p+direction : 0, restartOnActivate ? 1 : 0, active ? p-direction : 0};
                for (int target : targets) {
                    if (done || processed != revision) break;
                    if (target<1 || target>total || cache.count(target)) continue;
                    if (target==p && shown==p && uploadedVersion==ver &&
                        outputWidth.load()==w && !waitingForStart && error.empty()) continue;
                    lock.unlock();
                    Frame frame;
                    try {
                        frame = std::make_shared<deck::Frame>(deck::render(doc,target,w));
                    } catch (...) {
                        if (target==p) throw;
                        lock.lock();
                        continue;
                    }
                    lock.lock();
                    if (done) return;
                    if (ver!=fileVersion || w!=width) break;
                    // If this prefetch became the requested page, use it
                    // immediately instead of discarding and decoding again.
                    if (target==page || std::abs(target-page)==1 || (target==1 && restartOnActivate))
                        cache[target] = frame;
                    if (target==page) {
                        pending = std::move(frame);
                        refresh = true;
                    }
                }
            } catch (...) {
                if (!lock.owns_lock()) lock.lock();
                if (processed != revision) continue;
                error = "PDF를 열거나 표시할 수 없습니다. 파일 경로와 암호 설정을 확인하고 다시 읽어 주세요.";
                refresh = true;
                blog(LOG_WARNING, "[pdf-stage] Failed to open PDF or render page %d", p);
            }
        }
    }

    void run() noexcept {
        try {
            loop();
        } catch (...) {
            std::lock_guard lock(mu);
            error = "PDF 엔진을 시작할 수 없습니다.";
            refresh = true;
        }
    }

    void tick() {
        std::unique_lock lock(mu);
        if (!refresh) return;
        refresh = false;
        auto frame = std::move(pending);
        auto rev = revision;
        auto ver = fileVersion;
        int num = page;
        lock.unlock();
        if (frame) {
            const auto w=frame->width, h=frame->height;
            bool empty = frame->pixels.empty();
            bool reuse = !empty && texture && outputWidth.load()==w;
            obs_enter_graphics();
            auto *dest = reuse ? texture : empty ? nullptr :
                gs_texture_create(w,h,GS_BGRA,1,nullptr,GS_DYNAMIC);
            uint8_t *dst=nullptr;
            uint32_t stride=0;
            bool ok = empty || (dest && gs_texture_map(dest,&dst,&stride));
            if (ok && !empty) {
                const uint8_t *src=frame->pixels.data();
                if (stride==4*w) std::memcpy(dst,src,4ull*w*h);
                else for (unsigned y=0; y<h; ++y)
                    std::memcpy(dst+size_t(y)*stride,src+4ull*w*y,4ull*w);
                gs_texture_unmap(dest);
            }
            lock.lock();
            if (ok && (reuse || rev==revision)) {
                if (!reuse) std::swap(texture,dest);
                outputWidth = empty ? width : w;
                shown = texture ? num : 0;
                uploadedVersion = ver;
                if (rev==revision) waitingForStart = false;
                // A tap that arrived during the upload could have targeted
                // the old displayed page. Requeue it if it was not cached.
                if (rev!=revision && !pending && page!=shown) request();
            } else if (!ok && rev==revision) {
                error = "그래픽 메모리 부족: 해상도를 낮춰 보세요.";
            }
            lock.unlock();
            if (!reuse && dest) gs_texture_destroy(dest);
            obs_leave_graphics();
        }
        obs_source_update_properties(source);
    }

    void draw(gs_effect_t *effect) {
        if (!texture || !effect || waitingForStart) return;
        bool prev = gs_framebuffer_srgb_enabled();
        gs_enable_framebuffer_srgb(true);
        gs_effect_set_texture_srgb(gs_effect_get_param_by_name(effect, "image"), texture);
        gs_draw_sprite(texture, 0, 0, 0);
        gs_enable_framebuffer_srgb(prev);
    }
};

Deck *get(void *d) { return static_cast<Deck *>(d); }
template<Action A> bool button(obs_properties_t *, obs_property_t *, void *d)
{
    if (!d) return false;
    auto deck = get(d);
    if constexpr (A == Action::Jump) {
        auto s = obs_source_get_settings(deck->source);
        auto n = obs_data_get_int(s, "destination");
        obs_data_release(s);
        deck->change(A, static_cast<int>(n));
    } else deck->change(A);
    return false;
}
obs_properties_t *properties(void *d)
{
    auto props = obs_properties_create();
    obs_properties_add_path(props, "path", "PDF 파일", OBS_PATH_FILE, "PDF (*.pdf)", nullptr);
    obs_properties_add_bool(props, "restart_on_activate", "소스가 활성화되면 첫 페이지부터 시작");
    std::string status = "PDF 파일을 선택하세요.";
    int count = 0;
    if (d) {
        Deck *deck = get(d);
        std::lock_guard lock(deck->mu);
        count = deck->count;
        if (!deck->error.empty()) status = deck->error;
        else if (count) status = "현재 페이지   " + std::to_string(deck->shown) + "  /  " + std::to_string(count);
        else if (!deck->path.empty()) status = "PDF를 읽는 중입니다…";
    }
    obs_properties_add_text(props, "status", status.c_str(), OBS_TEXT_INFO);
    obs_properties_add_button2(props, "prev", "◀  이전 페이지", button<Action::Prev>, nullptr);
    obs_properties_add_button2(props, "next", "다음 페이지  ▶", button<Action::Next>, nullptr);
    obs_properties_add_int(props, "destination", "페이지 번호", 1, count ? count : 1000000, 1);
    obs_properties_add_button2(props, "jump", "해당 페이지로 이동", button<Action::Jump>, nullptr);
    obs_properties_add_button2(props, "first", "첫 페이지", button<Action::First>, nullptr);
    obs_properties_add_button2(props, "last", "마지막 페이지", button<Action::Last>, nullptr);
    auto list = obs_properties_add_list(props, "width", "화면 해상도", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(list, "1280 × 720", 1280);
    obs_property_list_add_int(list, "1920 × 1080", 1920);
    obs_property_list_add_int(list, "3840 × 2160", 3840);
    obs_properties_add_button2(props, "reload", "PDF 다시 읽기", button<Action::Reload>, nullptr);
    obs_properties_add_text(props, "help", "프리젠터: 프로그램 화면에 보이는 맨 위 PDF만 제어합니다. 기본 키는 Page Up / Page Down입니다.", OBS_TEXT_INFO);
    return props;
}

void *create(obs_data_t *s, obs_source_t *source)
{
    try {
        auto deck = std::make_unique<Deck>(source);
        deck->configure(s, true);
        auto *proc = obs_source_get_proc_handler(source);
        proc_handler_add(proc,"void pdf_prev()",[](void *d,calldata_t *) { get(d)->change(Action::Prev,1,true); },deck.get());
        proc_handler_add(proc,"void pdf_next()",[](void *d,calldata_t *) { get(d)->change(Action::Next,1,true); },deck.get());
        proc_handler_add(proc,"void pdf_first()",[](void *d,calldata_t *) { get(d)->change(Action::First,1,true); },deck.get());
        proc_handler_add(proc,"void pdf_last()",[](void *d,calldata_t *) { get(d)->change(Action::Last,1,true); },deck.get());
        return deck.release();
    } catch (...) { blog(LOG_ERROR, "[pdf-stage] Cannot create PDF worker"); return nullptr; }
}
} // namespace

const char *obs_module_name(void) { return "PDF 프레젠테이션"; }
const char *obs_module_description(void) { return "Local PDF slides and page controls for OBS on Windows."; }
const char *obs_module_author(void) { return "PDF Stage"; }
bool obs_module_load(void)
{
    char *path = obs_module_file("pdf-stage-engine.dll");
    if (!path) {
        blog(LOG_ERROR,"[pdf-stage] data/pdf-stage-engine.dll not found");
        return false;
    }
    bool ready=false;
    try {
        std::wstring w=deck::wide(path);
        wchar_t absolute[32768];
        DWORD n=GetFullPathNameW(w.c_str(),32768,absolute,nullptr);
        if (n && n<32768) ready=deck::engine.init(absolute);
    } catch (...) {}
    bfree(path);
    if (!ready) { blog(LOG_ERROR,"[pdf-stage] engine unavailable"); return false; }
    obs_source_info info{};
    info.id = "pdf_stage_source";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_SRGB | OBS_SOURCE_INTERACTION;
    info.icon_type = OBS_ICON_TYPE_SLIDESHOW;
    info.get_name = [](void *) { return "PDF 프레젠테이션"; };
    info.create = create;
    info.destroy = [](void *d) { delete get(d); };
    info.get_width = [](void *d) { return get(d)->outputWidth.load(); };
    info.get_height = [](void *d) { return get(d)->outputWidth.load()*9/16; };
    info.get_properties = properties;
    info.get_defaults = [](obs_data_t *s) {
        obs_data_set_default_int(s, "width", 1920);
        obs_data_set_default_int(s, "destination", 1);
        obs_data_set_default_int(s, "resume", 1);
        obs_data_set_default_bool(s, "restart_on_activate", false);
    };
    info.deactivate = [](void *d) { get(d)->deactivate(); };
    info.show = [](void *d) { get(d)->visibility(true); };
    info.hide = [](void *d) { get(d)->visibility(false); };
    info.activate = [](void *d) { get(d)->activate(); };
    info.update = [](void *d, obs_data_t *s) { get(d)->configure(s, false); };
    info.save = [](void *d, obs_data_t *s) {
        std::lock_guard lock(get(d)->mu);
        obs_data_set_int(s, "resume", get(d)->page);
    };
    info.video_tick = [](void *d, float) { get(d)->tick(); };
    info.video_render = [](void *d, gs_effect_t *e) { get(d)->draw(e); };
    info.mouse_click = [](void *d, const obs_mouse_event *e, int32_t b, bool up, uint32_t clicks) {
        if (b == MOUSE_LEFT && !up && clicks <= 1)
            get(d)->change(e->x < int(get(d)->outputWidth/2) ? Action::Prev : Action::Next);
    };
    obs_register_source(&info);
    presenter::start();
    blog(LOG_INFO, "[pdf-stage] PDF presentation source 1.4.0 loaded (idle cache release)");
    return true;
}

void obs_module_unload(void) { presenter::stop(); deck::engine.stop(); }
