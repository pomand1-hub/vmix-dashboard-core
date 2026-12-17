// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <obs-frontend-api.h>
#include <util/config-file.h>
#include <QApplication>
#include <QWidget>
#include <QKeyEvent>
#include <QPointer>
#include <QThread>

namespace presenter {
struct Command {
    const char *name, *title, *proc;
    obs_key_t key;
    obs_hotkey_id id = OBS_INVALID_HOTKEY_ID;
};
static Command commands[] = {
    {"pdf_stage.program.prev","PDF: 이전 페이지 (프로그램)","pdf_prev",OBS_KEY_PAGEUP},
    {"pdf_stage.program.next","PDF: 다음 페이지 (프로그램)","pdf_next",OBS_KEY_PAGEDOWN},
    {"pdf_stage.program.first","PDF: 첫 페이지 (프로그램)","pdf_first",OBS_KEY_NONE},
    {"pdf_stage.program.last","PDF: 마지막 페이지 (프로그램)","pdf_last",OBS_KEY_NONE}
};
static std::atomic<int> decks{0};
// OBS enumerates stack bottom first. Descend through visible nested scenes
// and groups. Retain only the topmost visible PDF, never an outgoing scene.
struct Selection {
    obs_source_t *pdf = nullptr;
    ~Selection() { if (pdf) obs_source_release(pdf); }
    static bool visit(obs_scene_t *, obs_sceneitem_t *item, void *opaque) {
        if (!obs_sceneitem_visible(item)) return true;
        auto *s = obs_sceneitem_get_source(item);
        if (!s || obs_source_removed(s)) return true;
        auto &pick = *static_cast<Selection *>(opaque);
        const char *id = obs_source_get_unversioned_id(s);
        if (id && !strcmp(id,"pdf_stage_source")) {
            auto *ref = obs_source_get_ref(s);
            if (pick.pdf) obs_source_release(pick.pdf);
            pick.pdf = ref;
        } else if (auto *child = obs_group_or_scene_from_source(s)) {
            obs_scene_enum_items(child, visit, opaque);
        }
        return true;
    }
};
static void run(Command *cmd) {
    if (!decks.load()) return;
    auto *root = obs_frontend_get_current_scene();
    if (!root) return;
    Selection pick;
    if (auto *scene = obs_scene_from_source(root)) obs_scene_enum_items(scene, Selection::visit, &pick);
    obs_source_release(root);
    if (!pick.pdf) return;
    calldata_t args{};
    proc_handler_call(obs_source_get_proc_handler(pick.pdf),cmd->proc,&args);
    calldata_free(&args);
}
static void applyProfile() {
    auto *config = obs_frontend_get_profile_config();
    for (auto &cmd : commands) {
        if (cmd.id == OBS_INVALID_HOTKEY_ID) continue;
        auto *json = config ? config_get_string(config,"Hotkeys",cmd.name) : nullptr;
        if (json) {
            auto *data = obs_data_create_from_json(json);
            auto *bindings = data ? obs_data_get_array(data,"bindings") : nullptr;
            obs_hotkey_load(cmd.id, bindings);
            obs_data_array_release(bindings);
            obs_data_release(data);
        } else {
            obs_key_combination_t c{0,cmd.key};
            obs_hotkey_load_bindings(cmd.id,&c,cmd.key == OBS_KEY_NONE ? 0 : 1);
        }
    }
}
struct Match {
    obs_key_t key;
    bool found = false;
    static bool check(void *data, size_t, obs_hotkey_binding_t *binding) {
        auto &m = *static_cast<Match *>(data);
        auto combo = obs_hotkey_binding_get_key_combination(binding);
        if (combo.modifiers || combo.key != m.key) return true;
        for (auto &cmd : commands) {
            if (cmd.id == obs_hotkey_binding_get_hotkey_id(binding)) {
                m.found = true;
                return false;
            }
        }
        return true;
    }
};
// Local Qt event filter, not a system key hook. Never intercept input in
// settings, other programs or text fields. OBS de-duplicates held keys.
class Guard final : public QObject {
public:
    bool eventFilter(QObject *, QEvent *e) override {
        auto type = e->type();
        if (!decks.load() || (type != QEvent::ShortcutOverride && type != QEvent::KeyPress &&
            type != QEvent::KeyRelease)) return false;
        auto *k = static_cast<QKeyEvent *>(e);
        if (k->modifiers() & ~Qt::KeypadModifier) return false;
        auto key = k->key()==Qt::Key_PageUp ? OBS_KEY_PAGEUP :
                   k->key()==Qt::Key_PageDown ? OBS_KEY_PAGEDOWN : OBS_KEY_NONE;
        if (key == OBS_KEY_NONE) return false;
        Match match{key};
        obs_enum_hotkey_bindings(Match::check,&match);
        if (!match.found) return false;
        k->accept();
        if (type != QEvent::ShortcutOverride && !k->isAutoRepeat())
            obs_hotkey_inject_event({0,key}, type == QEvent::KeyPress);
        return true;
    }
};
static Guard *guard = nullptr;
static void install() {
    auto *main = static_cast<QWidget *>(obs_frontend_get_main_window());
    if (!main || !guard) return;
    for (auto name : {"scenes","sources"}) {
        if (auto *w = main->findChild<QWidget *>(QString::fromLatin1(name)))
            w->installEventFilter(guard);
    }
}
static void frontend(enum obs_frontend_event e, void *) {
    if (e == OBS_FRONTEND_EVENT_FINISHED_LOADING) { applyProfile(); install(); }
    if (e == OBS_FRONTEND_EVENT_PROFILE_CHANGED) applyProfile();
}
static void pressed(void *data, obs_hotkey_id, obs_hotkey_t *, bool down) {
    if (!down || !guard || !decks.load()) return;
    auto *cmd = static_cast<Command *>(data);
    QMetaObject::invokeMethod(guard,[cmd] { run(cmd); },Qt::QueuedConnection);
}
static void start() {
    guard = new Guard;
    for (auto &cmd : commands)
        cmd.id = obs_hotkey_register_frontend(cmd.name,cmd.title,pressed,&cmd);
    obs_frontend_add_event_callback(frontend,nullptr);
    applyProfile();
    install();
}
static void stop() {
    obs_frontend_remove_event_callback(frontend,nullptr);
    for (auto &cmd : commands) {
        if (cmd.id != OBS_INVALID_HOTKEY_ID) obs_hotkey_unregister(cmd.id);
        cmd.id = OBS_INVALID_HOTKEY_ID;
    }
    delete guard;
    guard = nullptr;
}
}
