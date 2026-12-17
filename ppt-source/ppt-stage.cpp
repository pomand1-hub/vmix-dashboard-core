// SPDX-License-Identifier: GPL-2.0-or-later
#include "renderer.hpp"
#include <obs-module.h>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

OBS_DECLARE_MODULE()
#include "convert.hpp"

namespace {
enum class Action { Prev, Next, First, Last, Reload, Jump };
struct Deck {
    obs_source_t *source;
    obs_hotkey_id keys[4]{OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID};
    std::mutex mu;
    std::condition_variable cv;
    bool done = false, refresh = false;
    uint64_t revision = 0, fileVersion = 0;
    std::string path, error;
    unsigned width = 1920;
    int engine = 0;
    std::atomic<bool> activeOnly{true};
    int page = 1, count = 0, shown = 0;
    std::unique_ptr<deck::Frame> pending;
    gs_texture_t *texture = nullptr;
    std::atomic<unsigned> outputWidth{1920};
    std::thread worker;

    explicit Deck(obs_source_t *s) : source(s), worker([this] { run(); }) {}
    ~Deck() {
        for (auto id : keys) if (id != OBS_INVALID_HOTKEY_ID) obs_hotkey_unregister(id);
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
        pending.reset();
        error.clear();
        cv.notify_one();
    }

    void configure(obs_data_t *settings, bool initial) {
        std::string file = obs_data_get_string(settings, "path");
        std::replace(file.begin(), file.end(), '/', '\\');
        activeOnly = obs_data_get_bool(settings, "active_only");
        int mode = (int)obs_data_get_int(settings, "engine");
        auto resolution = obs_data_get_int(settings, "width");
        unsigned w = resolution == 3840 ? 3840 : (resolution == 1280 ? 1280 : 1920);
        std::lock_guard lock(mu);
        if (!initial && file == path && w == width && mode == engine) return;
        if (initial || path != file || mode != engine) {
            engine = mode;
            path = file;
            count = 0;
            shown = 0;
            ++fileVersion;
            page = initial ? (int)std::clamp<long long>(obs_data_get_int(settings, "resume"), 1, 1000000) : 1;
        }
        width = w;
        request();
    }
    void change(Action action, int number = 1) {
        std::lock_guard lock(mu);
        if (path.empty()) return;
        if (action == Action::Reload) {
            count = 0;
            ++fileVersion;
        } else {
            if (!count) return;
            int n = page;
            switch (action) {
            case Action::First: n = 1; break;
            case Action::Last: n = count; break;
            case Action::Prev: --n; break;
            case Action::Next: ++n; break;
            case Action::Jump: n = number; break;
            default: return;
            }
            n = std::clamp(n, 1, count);
            if (n == page && error.empty()) return;
            page = n;
        }
        request();
    }

    // All WinRT calls and PPT decoding stay on this worker. Only publish
    // the newest request; keep the last frame on air until it is ready.
    void loop() {
        uint64_t processed = 0, opened = 0;
        std::unique_ptr<stage::Temp> temp;
        deck::PdfDocument doc{nullptr};
        std::unique_ptr<deck::Frame> ahead;
        int aheadPage = 0;
        while (true) {
            std::unique_lock lock(mu);
            cv.wait(lock, [&] { return done || processed != revision; });
            if (done) break;
            processed = revision;
            auto file = path;
            auto ver = fileVersion;
            int mode = engine;
            int p = page;
            auto w = width;
            lock.unlock();
            try {
                if (ver != opened) {
                    doc = nullptr;
                    ahead.reset();
                    temp.reset();
                    if (!file.empty()) {
                        temp = std::make_unique<stage::Temp>();
                        stage::convert(file,mode,*temp,[this,ver] {
                            std::lock_guard guard(mu);
                            return done || fileVersion != ver;
                        });
                        doc = deck::open(winrt::to_string((temp->dir / L"slides.pdf").wstring()));
                    }
                    opened = ver;
                }
                int total = doc ? static_cast<int>(doc.PageCount()) : 0;
                p = std::clamp(p, 1, std::max(1, total));
                std::unique_ptr<deck::Frame> frame;
                if (ahead && aheadPage == p && ahead->width == w) frame = std::move(ahead);
                else if (total) frame = std::make_unique<deck::Frame>(deck::render(doc, p, w));
                else frame = std::make_unique<deck::Frame>();
                ahead.reset();
                lock.lock();
                if (done) break;
                if (processed != revision) continue;
                pending = std::move(frame);
                page = p;
                count = total;
                refresh = true;
                lock.unlock();
                if (p < total) {
                    try {
                        ahead = std::make_unique<deck::Frame>(deck::render(doc, p+1, w));
                        aheadPage = p+1;
                    } catch (...) { ahead.reset(); }
                }
            } catch (...) {
                if (!lock.owns_lock()) lock.lock();
                if (processed != revision) continue;
                try { throw; } catch (const stage::Failure &e) { error = e.why; }
                catch (...) { error = "슬라이드를 표시할 수 없습니다. 파일을 확인하고 다시 읽어 주세요."; }
                refresh = true;
                blog(LOG_WARNING, "[ppt-stage] Failed to open PPT or render page %d", p);
            }
        }
    }

    void run() noexcept {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            loop();
            winrt::uninit_apartment();
        } catch (...) {
            std::lock_guard lock(mu);
            error = "Windows 문서 엔진을 시작할 수 없습니다.";
            refresh = true;
        }
    }

    void tick() {
        std::unique_lock lock(mu);
        if (!refresh) return;
        refresh = false;
        auto frame = std::move(pending);
        auto rev = revision;
        int num = page;
        lock.unlock();
        if (frame) {
            gs_texture_t *next = nullptr;
            if (!frame->pixels.empty()) {
                const uint8_t *data = frame->pixels.data();
                obs_enter_graphics();
                next = gs_texture_create(frame->width, frame->height, GS_BGRA, 1, &data, 0);
                obs_leave_graphics();
            }
            lock.lock();
            if (rev == revision) {
                if (next || frame->pixels.empty()) {
                    std::swap(texture, next);
                    outputWidth = width;
                    shown = texture ? num : 0;
                } else {
                    error = "그래픽 메모리 부족: 해상도를 낮춰 보세요.";
                }
            }
            lock.unlock();
            if (next) {
                obs_enter_graphics();
                gs_texture_destroy(next);
                obs_leave_graphics();
            }
        }
        obs_source_update_properties(source);
    }

    void draw(gs_effect_t *effect) {
        if (!texture || !effect) return;
        bool prev = gs_framebuffer_srgb_enabled();
        gs_enable_framebuffer_srgb(true);
        gs_effect_set_texture_srgb(gs_effect_get_param_by_name(effect, "image"), texture);
        gs_draw_sprite(texture, 0, 0, 0);
        gs_enable_framebuffer_srgb(prev);
    }
};

Deck *get(void *d) { return static_cast<Deck *>(d); }
template<Action A> void key(void *d, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
    if (pressed && d && (!get(d)->activeOnly.load() || obs_source_active(get(d)->source))) get(d)->change(A);
}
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
    obs_properties_add_path(props, "path", "PPT 파일", OBS_PATH_FILE, "PowerPoint (*.pptx *.ppt)", nullptr);
    auto engine = obs_properties_add_list(props,"engine","변환 방식",OBS_COMBO_TYPE_LIST,OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(engine,"자동 (PowerPoint 우선)",0);
    obs_property_list_add_int(engine,"Microsoft PowerPoint",1);
    obs_property_list_add_int(engine,"LibreOffice Impress",2);
    obs_properties_add_bool(props,"active_only","송출 중인 소스만 단축키로 제어");
    std::string status = "PPT 또는 PPTX 파일을 선택하세요.";
    int count = 0;
    if (d) {
        Deck *deck = get(d);
        std::lock_guard lock(deck->mu);
        count = deck->count;
        if (!deck->error.empty()) status = deck->error;
        else if (count) status = "현재 슬라이드   " + std::to_string(deck->shown) + "  /  " + std::to_string(count);
        else if (!deck->path.empty()) status = "슬라이드 변환 중… 준비가 끝나면 슬라이드 수가 표시됩니다.";
    }
    obs_properties_add_text(props, "status", status.c_str(), OBS_TEXT_INFO);
    obs_properties_add_button2(props, "prev", "◀  이전 슬라이드", button<Action::Prev>, nullptr);
    obs_properties_add_button2(props, "next", "다음 슬라이드  ▶", button<Action::Next>, nullptr);
    obs_properties_add_int(props, "destination", "슬라이드 번호", 1, count ? count : 1000000, 1);
    obs_properties_add_button2(props, "jump", "해당 슬라이드로 이동", button<Action::Jump>, nullptr);
    obs_properties_add_button2(props, "first", "첫 슬라이드", button<Action::First>, nullptr);
    obs_properties_add_button2(props, "last", "마지막 슬라이드", button<Action::Last>, nullptr);
    auto list = obs_properties_add_list(props, "width", "화면 해상도", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(list, "1280 × 720", 1280);
    obs_property_list_add_int(list, "1920 × 1080", 1920);
    obs_property_list_add_int(list, "3840 × 2160", 3840);
    obs_properties_add_button2(props, "reload", "PPT 다시 읽기", button<Action::Reload>, nullptr);
    obs_properties_add_text(props, "help", "정지 슬라이드만 표시합니다. 설정 → 단축키에서 PPT 이전·다음에 프리젠터 버튼을 등록하세요.", OBS_TEXT_INFO);
    return props;
}

void *create(obs_data_t *s, obs_source_t *source)
{
    try {
        auto deck = std::make_unique<Deck>(source);
        deck->configure(s, true);
        deck->keys[0] = obs_hotkey_register_source(source,"ppt_stage.prev","PPT: 이전 슬라이드",key<Action::Prev>,deck.get());
        deck->keys[1] = obs_hotkey_register_source(source,"ppt_stage.next","PPT: 다음 슬라이드",key<Action::Next>,deck.get());
        deck->keys[2] = obs_hotkey_register_source(source,"ppt_stage.first","PPT: 첫 슬라이드",key<Action::First>,deck.get());
        deck->keys[3] = obs_hotkey_register_source(source,"ppt_stage.last","PPT: 마지막 슬라이드",key<Action::Last>,deck.get());
        return deck.release();
    } catch (...) { blog(LOG_ERROR, "[ppt-stage] Cannot create PPT worker"); return nullptr; }
}
} // namespace

const char *obs_module_name(void) { return "PPT 프레젠테이션"; }
const char *obs_module_description(void) { return "PowerPoint slides and presenter controls for Windows."; }
const char *obs_module_author(void) { return "PPT Stage"; }
bool obs_module_load(void)
{
    obs_source_info info{};
    info.id = "ppt_stage_source";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_SRGB | OBS_SOURCE_INTERACTION;
    info.icon_type = OBS_ICON_TYPE_SLIDESHOW;
    info.get_name = [](void *) { return "PPT 프레젠테이션"; };
    info.create = create;
    info.destroy = [](void *d) { delete get(d); };
    info.get_width = [](void *d) { return get(d)->outputWidth.load(); };
    info.get_height = [](void *d) { return get(d)->outputWidth.load()*9/16; };
    info.get_properties = properties;
    info.get_defaults = [](obs_data_t *s) {
        obs_data_set_default_bool(s,"active_only",true);
        obs_data_set_default_int(s, "width", 1920);
        obs_data_set_default_int(s, "destination", 1);
        obs_data_set_default_int(s, "resume", 1);
    };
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
    blog(LOG_INFO, "[ppt-stage] PPT presentation source 1.0.0 loaded");
    return true;
}
