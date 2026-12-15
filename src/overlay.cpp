#include "overlay.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <gdk/gdkkeysyms.h>
#include <gdk/gdkx.h>
#include <glib-unix.h>
#include <limits>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

namespace i3tv {
namespace {

std::string log_file_path() {
    const char* xdg = std::getenv("XDG_RUNTIME_DIR");
    if (xdg && *xdg) {
        return std::string(xdg) + "/i3tileview.log";
    }
    char buf[128];
    std::snprintf(buf, sizeof(buf), "/tmp/i3tileview-%u.log",
                  static_cast<unsigned>(::getuid()));
    return buf;
}

void log_msg(const char* fmt, ...) {
    static bool first_call = true;
    std::string path = log_file_path();
    FILE* fp = std::fopen(path.c_str(), first_call ? "w" : "a");
    first_call = false;
    if (!fp) return;

    std::time_t now = std::time(nullptr);
    std::tm tm_now{};
    localtime_r(&now, &tm_now);
    char tbuf[32];
    std::strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &tm_now);
    std::fprintf(fp, "[%s] ", tbuf);

    va_list args;
    va_start(args, fmt);
    std::vfprintf(fp, fmt, args);
    va_end(args);
    std::fputc('\n', fp);
    std::fclose(fp);
}

void pop_last_utf8_char(std::string& s) {
    while (!s.empty()) {
        unsigned char c = static_cast<unsigned char>(s.back());
        s.pop_back();
        // Stop once we remove the leading byte (ASCII or >= 0xC0)
        if ((c & 0xC0) != 0x80) break;
    }
}

std::string utf32_to_utf8(uint32_t cp) {
    char buf[5]{};
    int len = g_unichar_to_utf8(static_cast<gunichar>(cp), buf);
    return std::string(buf, static_cast<size_t>(std::max(0, len)));
}

}  // namespace

OverviewApp::OverviewApp(const Config& cfg, bool daemon_mode)
    : cfg_(cfg), daemon_mode_(daemon_mode) {
    mode_ = (cfg_.default_mode == "grid") ? ViewMode::Grid : ViewMode::Topology;
}

OverviewApp::~OverviewApp() {
    shutdown();
}

bool OverviewApp::init() {
    if (!i3_.connect()) {
        std::fprintf(stderr, "i3tileview: failed to connect to i3 IPC socket\n");
        return false;
    }
    cache_.init();

    window_ = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_window_set_title(GTK_WINDOW(window_), "i3tileview");
    gtk_window_set_decorated(GTK_WINDOW(window_), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window_), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(window_), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(window_), TRUE);
    gtk_widget_set_app_paintable(window_, TRUE);
    gtk_widget_set_can_focus(window_, TRUE);

    GdkScreen* screen = gtk_widget_get_screen(window_);
    if (GdkVisual* rgba = gdk_screen_get_rgba_visual(screen)) {
        gtk_widget_set_visual(window_, rgba);
    }

    area_ = gtk_drawing_area_new();
    gtk_widget_set_can_focus(area_, TRUE);
    gtk_widget_add_events(area_,
                          GDK_BUTTON_PRESS_MASK |
                          GDK_BUTTON_RELEASE_MASK |
                          GDK_POINTER_MOTION_MASK |
                          GDK_SCROLL_MASK |
                          GDK_SMOOTH_SCROLL_MASK |
                          GDK_KEY_PRESS_MASK);
    gtk_container_add(GTK_CONTAINER(window_), area_);

    g_signal_connect(area_, "draw", G_CALLBACK(on_draw), this);
    g_signal_connect(area_, "button-press-event", G_CALLBACK(on_button_press), this);
    g_signal_connect(area_, "button-release-event", G_CALLBACK(on_button_release), this);
    g_signal_connect(area_, "motion-notify-event", G_CALLBACK(on_motion), this);
    g_signal_connect(area_, "scroll-event", G_CALLBACK(on_scroll), this);
    g_signal_connect(window_, "key-press-event", G_CALLBACK(on_key_press), this);

    // Realize early so own_xid_ is known and initial cache warm-up works
    gtk_widget_realize(window_);
    if (GdkWindow* gw = gtk_widget_get_window(window_)) {
        own_xid_ = static_cast<uint32_t>(GDK_WINDOW_XID(gw));
        XClassHint hint{};
        char res_name[] = "i3tileview";
        char res_class[] = "i3tileview";
        hint.res_name = res_name;
        hint.res_class = res_class;
        XSetClassHint(GDK_WINDOW_XDISPLAY(gw), own_xid_, &hint);
    }

    refresh_snapshot(cfg_.enable_thumbnails);

    if (daemon_mode_) {
        setup_event_stream();
        periodic_timer_id_ = g_timeout_add_seconds(
            static_cast<guint>(std::max(1, cfg_.refresh_interval_sec)),
            on_periodic_capture, this);
    }

    return true;
}

void OverviewApp::shutdown() {
    ungrab_keyboard();

    auto remove_src = [](unsigned int& id) {
        if (id != 0) {
            g_source_remove(id);
            id = 0;
        }
    };
    remove_src(event_watch_id_);
    remove_src(periodic_timer_id_);
    remove_src(debounce_capture_id_);
    remove_src(secondary_capture_id_);
    remove_src(visible_capture_id_);
    remove_src(visible_capture_followup_id_);
    remove_src(refresh_timer_id_);
    remove_src(deferred_cmd_id_);
    remove_src(grab_retry_id_);
    remove_src(reconnect_id_);

    events_.disconnect();
    i3_.disconnect();
    cache_.shutdown();

    if (window_) {
        gtk_widget_destroy(window_);
        window_ = nullptr;
        area_ = nullptr;
    }
}

void OverviewApp::setup_event_stream() {
    if (event_watch_id_ != 0) {
        g_source_remove(event_watch_id_);
        event_watch_id_ = 0;
    }
    if (events_.connect_and_subscribe()) {
        event_watch_id_ = g_unix_fd_add(events_.fd(), G_IO_IN,
                                        reinterpret_cast<GUnixFDSourceFunc>(on_i3_event_fd), this);
    } else if (reconnect_id_ == 0) {
        reconnect_id_ = g_timeout_add(500, [](gpointer data) -> gboolean {
            auto* self = static_cast<OverviewApp*>(data);
            self->reconnect_id_ = 0;
            self->setup_event_stream();
            return G_SOURCE_REMOVE;
        }, this);
    }
}

void OverviewApp::handle_i3_events() {
    std::vector<I3Event> evs;
    if (!events_.read_pending_events(evs)) {
        events_.disconnect();
        if (event_watch_id_ != 0) {
            g_source_remove(event_watch_id_);
            event_watch_id_ = 0;
        }
        if (reconnect_id_ == 0) {
            reconnect_id_ = g_timeout_add(500, [](gpointer data) -> gboolean {
                auto* self = static_cast<OverviewApp*>(data);
                self->reconnect_id_ = 0;
                self->i3_.connect();
                self->setup_event_stream();
                return G_SOURCE_REMOVE;
            }, this);
        }
        return;
    }

    bool need_capture = false;
    bool need_ui_refresh = false;
    for (const auto& ev : evs) {
        if (ev.change == "close" && ev.container_xid != 0) {
            cache_.evict(ev.container_xid);
            need_ui_refresh = true;
        } else if (ev.change == "restart") {
            events_.disconnect();
            i3_.disconnect();
        } else if (ev.change == "focus" || ev.change == "new" ||
                   ev.change == "move" || ev.change == "title" ||
                   ev.change == "floating" || ev.change == "init" ||
                   ev.change == "empty" || ev.change == "rename" ||
                   ev.change == "restored") {
            need_capture = true;
            need_ui_refresh = true;
        }
    }

    if (visible_ && need_ui_refresh) {
        if (!state_.dragging) {
            schedule_refresh(35);
            if (need_capture) {
                schedule_live_capture();
            }
        }
    } else if (!visible_ && need_capture && cfg_.enable_thumbnails) {
        if (debounce_capture_id_ != 0) {
            g_source_remove(debounce_capture_id_);
        }
        debounce_capture_id_ = g_timeout_add(180, [](gpointer data) -> gboolean {
            auto* self = static_cast<OverviewApp*>(data);
            self->debounce_capture_id_ = 0;
            if (!self->visible_) {
                self->refresh_snapshot(true);
            }
            return G_SOURCE_REMOVE;
        }, this);

        // Secondary delayed capture so newly mapped Electron/Qt/Gecko windows finish repainting
        if (secondary_capture_id_ != 0) {
            g_source_remove(secondary_capture_id_);
        }
        secondary_capture_id_ = g_timeout_add(750, [](gpointer data) -> gboolean {
            auto* self = static_cast<OverviewApp*>(data);
            self->secondary_capture_id_ = 0;
            if (!self->visible_) {
                self->refresh_snapshot(true);
            }
            return G_SOURCE_REMOVE;
        }, this);
    }
}

gboolean OverviewApp::on_i3_event_fd(int /*fd*/, GIOCondition /*cond*/, gpointer data) {
    static_cast<OverviewApp*>(data)->handle_i3_events();
    return G_SOURCE_CONTINUE;
}

gboolean OverviewApp::on_periodic_capture(gpointer data) {
    auto* self = static_cast<OverviewApp*>(data);
    if (!self->cfg_.enable_thumbnails) return G_SOURCE_CONTINUE;
    if (!self->visible_) {
        self->refresh_snapshot(true);
    } else if (self->cache_.has_composite() && !self->state_.dragging) {
        self->refresh_snapshot(true);
        self->queue_redraw();
    }
    return G_SOURCE_CONTINUE;
}

void OverviewApp::refresh_snapshot(bool capture_now) {
    DesktopSnapshot fresh;
    if (!i3_.fetch_snapshot(fresh, own_xid_)) {
        return;
    }
    snap_ = std::move(fresh);
    if (capture_now && cfg_.enable_thumbnails) {
        CaptureStats st = cache_.capture_visible(snap_, cfg_.thumb_max_size);
        log_msg("capture_visible captured=%d skipped=%d cached=%zu (%.1f ms)",
                st.captured, st.skipped, cache_.cached_count(), st.elapsed_ms);
    }
    relayout();
    ensure_selection_valid();
}

void OverviewApp::relayout() {
    GdkScreen* screen = gtk_widget_get_screen(window_);
    double res = screen ? gdk_screen_get_resolution(screen) : -1.0;
    dpi_ = (res > 40.0) ? res : 96.0;

    double w = snap_.focused_output_rect.w > 0 ? snap_.focused_output_rect.w : 1920.0;
    double h = snap_.focused_output_rect.h > 0 ? snap_.focused_output_rect.h : 1080.0;

    layout_ = compute_layout(snap_, mode_, w, h, dpi_);
    state_.scroll_y = std::clamp(state_.scroll_y, 0.0, layout_.max_scroll);
}

void OverviewApp::queue_redraw() {
    if (area_ && visible_) {
        gtk_widget_queue_draw(area_);
    }
}

void OverviewApp::schedule_refresh(int delay_ms) {
    if (refresh_timer_id_ != 0) {
        g_source_remove(refresh_timer_id_);
    }
    refresh_timer_id_ = g_timeout_add(static_cast<guint>(delay_ms), [](gpointer data) -> gboolean {
        auto* self = static_cast<OverviewApp*>(data);
        self->refresh_timer_id_ = 0;
        if (self->visible_ && !self->state_.dragging) {
            self->refresh_snapshot(false);
            self->queue_redraw();
        }
        return G_SOURCE_REMOVE;
    }, this);
}

void OverviewApp::schedule_live_capture() {
    if (!cfg_.enable_thumbnails || !cache_.has_composite()) return;

    if (visible_capture_id_ != 0) {
        g_source_remove(visible_capture_id_);
    }
    visible_capture_id_ = g_timeout_add(130, [](gpointer data) -> gboolean {
        auto* self = static_cast<OverviewApp*>(data);
        self->visible_capture_id_ = 0;
        if (self->visible_ && !self->state_.dragging) {
            self->refresh_snapshot(true);
            self->queue_redraw();
        }
        return G_SOURCE_REMOVE;
    }, this);

    if (visible_capture_followup_id_ != 0) {
        g_source_remove(visible_capture_followup_id_);
    }
    visible_capture_followup_id_ = g_timeout_add(400, [](gpointer data) -> gboolean {
        auto* self = static_cast<OverviewApp*>(data);
        self->visible_capture_followup_id_ = 0;
        if (self->visible_ && !self->state_.dragging) {
            self->refresh_snapshot(true);
            self->queue_redraw();
        }
        return G_SOURCE_REMOVE;
    }, this);
}

bool OverviewApp::try_grab_keyboard() {
    if (!window_) return false;
    GdkWindow* gw = gtk_widget_get_window(window_);
    if (!gw) return false;

    Display* dpy = GDK_WINDOW_XDISPLAY(gw);
    Window xwin = GDK_WINDOW_XID(gw);
    int status = XGrabKeyboard(dpy, xwin, True, GrabModeAsync, GrabModeAsync, CurrentTime);
    XFlush(dpy);
    return status == GrabSuccess;
}

void OverviewApp::ungrab_keyboard() {
    if (grab_retry_id_ != 0) {
        g_source_remove(grab_retry_id_);
        grab_retry_id_ = 0;
    }
    if (!window_) return;
    if (GdkWindow* gw = gtk_widget_get_window(window_)) {
        Display* dpy = GDK_WINDOW_XDISPLAY(gw);
        XUngrabKeyboard(dpy, CurrentTime);
        XFlush(dpy);
    }
}

void OverviewApp::show() {
    if (visible_) return;

    // Reset transient interaction state
    state_ = RenderState{};
    left_pressed_ = false;

    refresh_snapshot(cfg_.enable_thumbnails);

    // Select currently focused window initially
    for (const auto* tb : layout_.all_tiles) {
        if (tb->win.focused) {
            state_.selected_con_id = tb->win.con_id;
            break;
        }
    }
    ensure_selection_valid();

    int mx = static_cast<int>(snap_.focused_output_rect.x);
    int my = static_cast<int>(snap_.focused_output_rect.y);
    int mw = static_cast<int>(layout_.width);
    int mh = static_cast<int>(layout_.height);

    gtk_window_move(GTK_WINDOW(window_), mx, my);
    gtk_window_resize(GTK_WINDOW(window_), mw, mh);
    gtk_widget_set_size_request(area_, mw, mh);

    visible_ = true;
    log_msg("show output=%s (%dx%d @ %.0fdpi) workspaces=%zu windows=%d",
            snap_.focused_output.c_str(), mw, mh, dpi_,
            snap_.workspaces.size(), snap_.total_window_count());
    gtk_widget_show_all(window_);
    gtk_window_present(GTK_WINDOW(window_));
    gtk_widget_grab_focus(window_);

    if (!try_grab_keyboard()) {
        grab_retries_ = 0;
        grab_retry_id_ = g_timeout_add(15, [](gpointer data) -> gboolean {
            auto* self = static_cast<OverviewApp*>(data);
            if (!self->visible_) {
                self->grab_retry_id_ = 0;
                return G_SOURCE_REMOVE;
            }
            if (self->try_grab_keyboard() || ++self->grab_retries_ >= 10) {
                self->grab_retry_id_ = 0;
                return G_SOURCE_REMOVE;
            }
            return G_SOURCE_CONTINUE;
        }, this);
    }

    queue_redraw();
}

void OverviewApp::hide() {
    if (!visible_) return;
    visible_ = false;
    left_pressed_ = false;
    state_.dragging = false;
    state_.menu.open = false;

    if (visible_capture_id_ != 0) {
        g_source_remove(visible_capture_id_);
        visible_capture_id_ = 0;
    }
    if (visible_capture_followup_id_ != 0) {
        g_source_remove(visible_capture_followup_id_);
        visible_capture_followup_id_ = 0;
    }

    ungrab_keyboard();
    gtk_widget_hide(window_);

    if (GdkDisplay* gdpy = gtk_widget_get_display(window_)) {
        gdk_display_sync(gdpy);
    }
    if (GdkWindow* gw = gtk_widget_get_window(window_)) {
        XSync(GDK_WINDOW_XDISPLAY(gw), False);
    }
    log_msg("hide");
    if (on_hide_cb_) {
        on_hide_cb_();
    }
}

void OverviewApp::toggle() {
    if (visible_) hide();
    else show();
}

void OverviewApp::ensure_selection_valid() {
    auto matches_sel = [&](int64_t cid) -> bool {
        if (cid == 0) return false;
        for (const auto* tb : layout_.all_tiles) {
            if (tb->win.con_id == cid && matches_filter(tb->win, state_.filter_query)) {
                return true;
            }
        }
        return false;
    };
    if (matches_sel(state_.selected_con_id)) return;

    state_.selected_con_id = 0;
    for (const auto* tb : layout_.all_tiles) {
        if (matches_filter(tb->win, state_.filter_query)) {
            state_.selected_con_id = tb->win.con_id;
            return;
        }
    }
}

void OverviewApp::move_selection_spatial(int dx, int dy) {
    std::vector<const TileBox*> candidates;
    for (const auto* tb : layout_.all_tiles) {
        if (matches_filter(tb->win, state_.filter_query)) {
            candidates.push_back(tb);
        }
    }
    if (candidates.empty()) return;

    const TileBox* current = nullptr;
    for (const auto* tb : candidates) {
        if (tb->win.con_id == state_.selected_con_id) {
            current = tb;
            break;
        }
    }
    if (!current) {
        state_.selected_con_id = candidates[0]->win.con_id;
        queue_redraw();
        return;
    }

    auto center_of = [&](const TileBox* tb) -> std::pair<double, double> {
        double cy = tb->rect.y + tb->rect.h * 0.5;
        if (!tb->is_scratchpad_chip) cy -= state_.scroll_y;
        return {tb->rect.x + tb->rect.w * 0.5, cy};
    };

    auto [cx, cy] = center_of(current);
    const TileBox* best = nullptr;
    double best_score = std::numeric_limits<double>::max();

    for (const auto* tb : candidates) {
        if (tb == current) continue;
        auto [tx, ty] = center_of(tb);
        double vx = tx - cx;
        double vy = ty - cy;
        double along = vx * dx + vy * dy;
        if (along <= 1.0) continue;
        double ortho = std::abs(vx * dy - vy * dx);
        double score = along + ortho * 2.2;
        if (score < best_score) {
            best_score = score;
            best = tb;
        }
    }

    if (best) {
        state_.selected_con_id = best->win.con_id;
        if (best->win.group_id != 0) {
            state_.preview_tab_by_group[best->win.group_id] = best->win.con_id;
        }
        if (!best->is_scratchpad_chip) {
            double top = best->rect.y - layout_.viewport_rect.y - 16.0;
            double bot = best->rect.y + best->rect.h -
                         (layout_.viewport_rect.y + layout_.viewport_rect.h) + 16.0;
            if (top < state_.scroll_y) {
                state_.scroll_y = std::clamp(top, 0.0, layout_.max_scroll);
            } else if (bot > state_.scroll_y) {
                state_.scroll_y = std::clamp(bot, 0.0, layout_.max_scroll);
            }
        }
        queue_redraw();
    }
}

void OverviewApp::schedule_i3_command(const std::string& primary_cmd,
                                      const std::string& fallback_cmd) {
    if (deferred_cmd_id_ != 0) {
        g_source_remove(deferred_cmd_id_);
        deferred_cmd_id_ = 0;
    }
    if (!daemon_mode_) {
        // Standalone mode quits on hide; wait briefly for X11 unmap/EnterNotify to settle
        g_usleep(25000);
        std::string err;
        bool ok = i3_.run_command(primary_cmd, &err);
        log_msg("i3_cmd(sync) '%s' -> %s (%s)", primary_cmd.c_str(),
                ok ? "ok" : "FAIL", err.c_str());
        if (!ok && !fallback_cmd.empty()) {
            std::string ferr;
            bool fok = i3_.run_command(fallback_cmd, &ferr);
            log_msg("i3_cmd(sync fallback) '%s' -> %s (%s)", fallback_cmd.c_str(),
                    fok ? "ok" : "FAIL", ferr.c_str());
        }
        return;
    }

    struct PendingCmd {
        OverviewApp* app;
        std::string primary;
        std::string fallback;
    };
    auto* payload = new PendingCmd{this, primary_cmd, fallback_cmd};
    deferred_cmd_id_ = g_timeout_add(25, [](gpointer data) -> gboolean {
        auto* p = static_cast<PendingCmd*>(data);
        p->app->deferred_cmd_id_ = 0;
        std::string err;
        bool ok = p->app->i3_.run_command(p->primary, &err);
        log_msg("i3_cmd(25ms) '%s' -> %s (%s)", p->primary.c_str(),
                ok ? "ok" : "FAIL", err.c_str());
        if (!ok && !p->fallback.empty()) {
            std::string ferr;
            bool fok = p->app->i3_.run_command(p->fallback, &ferr);
            log_msg("i3_cmd(25ms fallback) '%s' -> %s (%s)", p->fallback.c_str(),
                    fok ? "ok" : "FAIL", ferr.c_str());
        }
        delete p;
        return G_SOURCE_REMOVE;
    }, payload);
}

void OverviewApp::focus_window_and_hide(WindowInfo win) {
    std::string primary;
    std::string fallback;
    char buf[512];

    if (win.in_scratchpad) {
        std::snprintf(buf, sizeof(buf), "[con_id=%lld] scratchpad show; [con_id=%lld] focus",
                      static_cast<long long>(win.con_id),
                      static_cast<long long>(win.con_id));
        primary = buf;
    } else if (!win.workspace_name.empty()) {
        std::string ws_esc = escape_i3_arg(win.workspace_name);
        std::snprintf(buf, sizeof(buf),
                      "workspace --no-auto-back-and-forth \"%s\"; [con_id=%lld] focus",
                      ws_esc.c_str(), static_cast<long long>(win.con_id));
        primary = buf;
        if (win.xid != 0) {
            std::snprintf(buf, sizeof(buf),
                          "workspace --no-auto-back-and-forth \"%s\"; [id=%u] focus",
                          ws_esc.c_str(), win.xid);
            fallback = buf;
        }
    } else {
        std::snprintf(buf, sizeof(buf), "[con_id=%lld] focus",
                      static_cast<long long>(win.con_id));
        primary = buf;
    }

    log_msg("focus_window con_id=%lld xid=0x%x ws='%s' title='%s'",
            static_cast<long long>(win.con_id), win.xid,
            win.workspace_name.c_str(), win.title.c_str());

    if (daemon_mode_) {
        hide();
        schedule_i3_command(primary, fallback);
    } else {
        // Defer on_hide_cb_ until after deferred command executes
        auto saved_cb = std::move(on_hide_cb_);
        on_hide_cb_ = nullptr;
        hide();
        schedule_i3_command(primary, fallback);
        if (saved_cb) saved_cb();
    }
}

void OverviewApp::switch_workspace_and_hide(std::string ws_name) {
    std::string cmd = "workspace --no-auto-back-and-forth \"" + escape_i3_arg(ws_name) + "\"";
    log_msg("switch_workspace ws='%s'", ws_name.c_str());
    if (daemon_mode_) {
        hide();
        schedule_i3_command(cmd);
    } else {
        auto saved_cb = std::move(on_hide_cb_);
        on_hide_cb_ = nullptr;
        hide();
        schedule_i3_command(cmd);
        if (saved_cb) saved_cb();
    }
}

void OverviewApp::update_hover(double px, double py) {
    if (state_.menu.open) {
        int new_idx = -1;
        for (size_t i = 0; i < state_.menu.items.size(); ++i) {
            if (state_.menu.items[i].rect.contains(px, py)) {
                new_idx = static_cast<int>(i);
                break;
            }
        }
        if (new_idx != state_.menu.hovered_index) {
            state_.menu.hovered_index = new_idx;
            queue_redraw();
        }
        return;
    }

    int64_t prev_con = state_.hovered_con_id;
    int64_t prev_tab = state_.hovered_tab_con_id;
    int64_t prev_group = state_.hovered_group_id;
    bool prev_close = state_.hovered_close;
    bool prev_pclose = state_.hovered_preview_close;
    std::string prev_ws = state_.hovered_ws_name;
    bool prev_nw = state_.hovered_new_ws;
    bool prev_sp = state_.hovered_scratchpad;
    bool prev_mt = state_.hovered_mode_topology;
    bool prev_mg = state_.hovered_mode_grid;
    auto prev_map = state_.preview_tab_by_group;

    state_.hovered_con_id = 0;
    state_.hovered_tab_con_id = 0;
    state_.hovered_group_id = 0;
    state_.hovered_close = false;
    state_.hovered_preview_close = false;
    state_.hovered_ws_name.clear();
    state_.hovered_new_ws = layout_.new_ws_zone_rect.contains(px, py);
    state_.hovered_scratchpad = false;
    state_.hovered_mode_topology = layout_.mode_topology_rect.contains(px, py);
    state_.hovered_mode_grid = layout_.mode_grid_rect.contains(px, py);

    const ContainerGroupBox* grp = hit_test_container_group(layout_, px, py, state_.scroll_y);
    for (auto it = state_.preview_tab_by_group.begin(); it != state_.preview_tab_by_group.end();) {
        if (!grp || it->first != grp->group_id) {
            it = state_.preview_tab_by_group.erase(it);
        } else {
            ++it;
        }
    }

    if (const TileBox* tb = hit_test_tile(layout_, px, py, state_.scroll_y)) {
        state_.hovered_con_id = tb->win.con_id;
        if (tb->is_tab_item) {
            state_.hovered_tab_con_id = tb->win.con_id;
            state_.hovered_group_id = tb->win.group_id;
            state_.hovered_close = (tb->close_btn_rect.w > 0.0) &&
                                   hit_test_close_btn(*tb, px, py, state_.scroll_y);
            state_.preview_tab_by_group[tb->win.group_id] = tb->win.con_id;
        } else {
            state_.hovered_close = !tb->is_scratchpad_chip &&
                                   hit_test_close_btn(*tb, px, py, state_.scroll_y);
        }
    } else if (grp) {
        state_.hovered_group_id = grp->group_id;
        if (const TileBox* disp = resolve_group_displayed_tab(*grp, state_)) {
            state_.hovered_con_id = disp->win.con_id;
        }
        Rect pcb = grp->preview_close_btn_rect;
        pcb.y -= state_.scroll_y;
        state_.hovered_preview_close = pcb.contains(px, py);
    } else if (layout_.scratchpad_zone_rect.contains(px, py)) {
        state_.hovered_scratchpad = true;
    } else if (const WorkspaceBox* wb = hit_test_workspace_header(layout_, px, py, state_.scroll_y)) {
        state_.hovered_ws_name = wb->ws.name;
    }

    if (prev_con != state_.hovered_con_id || prev_tab != state_.hovered_tab_con_id ||
        prev_group != state_.hovered_group_id || prev_close != state_.hovered_close ||
        prev_pclose != state_.hovered_preview_close || prev_ws != state_.hovered_ws_name ||
        prev_nw != state_.hovered_new_ws || prev_sp != state_.hovered_scratchpad ||
        prev_mt != state_.hovered_mode_topology || prev_mg != state_.hovered_mode_grid ||
        prev_map != state_.preview_tab_by_group) {
        queue_redraw();
    }
}

namespace {
DropEdge compute_drop_edge_rect(const Rect& rect, double px, double py, double scroll_y, bool apply_scroll = true) {
    double ry = apply_scroll ? (rect.y - scroll_y) : rect.y;
    double ux = std::clamp((px - rect.x) / std::max(1.0, rect.w), 0.0, 1.0);
    double uy = std::clamp((py - ry) / std::max(1.0, rect.h), 0.0, 1.0);
    if (rect.h > rect.w * 1.2) {
        if (uy < 0.35) return DropEdge::Top;
        if (uy > 0.65) return DropEdge::Bottom;
        return (ux < 0.5) ? DropEdge::Left : DropEdge::Right;
    }
    if (uy < 0.20) return DropEdge::Top;
    if (uy > 0.80) return DropEdge::Bottom;
    return (ux < 0.5) ? DropEdge::Left : DropEdge::Right;
}

const ContainerGroupBox* find_group_in_ws(const WorkspaceBox& wb, int64_t group_id) {
    for (const auto& grp : wb.groups) {
        if (grp.group_id == group_id) return &grp;
    }
    return nullptr;
}

const TileBox* pick_group_insert_target(const ContainerGroupBox& grp, const TileBox* disp) {
    // Prefer a direct leaf child of grp so `move container to mark` joins grp itself
    // instead of descending into a 1-child split wrapper inside grp.
    if (disp && disp->win.parent_con_id == grp.group_id) return disp;
    for (const auto& tb : grp.tab_tiles) {
        if (tb.win.group_active && tb.win.parent_con_id == grp.group_id) return &tb;
    }
    for (const auto& tb : grp.tab_tiles) {
        if (tb.win.parent_con_id == grp.group_id) return &tb;
    }
    return disp;
}

DropEdge compute_group_or_edge_drop(const ContainerGroupBox& grp,
                                    double px,
                                    double py,
                                    double scroll_y) {
    double prev_top = grp.preview_rect.y - scroll_y;
    if (py < prev_top) {
        return DropEdge::IntoGroup;
    }
    double ux = std::clamp((px - grp.preview_rect.x) / std::max(1.0, grp.preview_rect.w), 0.0, 1.0);
    double uy = std::clamp((py - prev_top) / std::max(1.0, grp.preview_rect.h), 0.0, 1.0);
    if (ux >= 0.18 && ux <= 0.82 && uy >= 0.18 && uy <= 0.82) {
        return DropEdge::IntoGroup;
    }
    return compute_drop_edge_rect(grp.preview_rect, px, py, scroll_y);
}
}  // namespace

void OverviewApp::update_drag(double px, double py) {
    state_.drag_cursor_x = px;
    state_.drag_cursor_y = py;
    state_.drop_kind = DropKind::Idle;
    state_.drop_ws_name.clear();
    state_.drop_target_con_id = 0;
    state_.drop_group_id = 0;
    state_.drop_reorder_tab = false;
    state_.drop_edge = DropEdge::Unset;

    if (layout_.scratchpad_zone_rect.contains(px, py)) {
        if (!state_.drag_win.in_scratchpad) {
            state_.drop_kind = DropKind::MoveScratchpad;
        }
        queue_redraw();
        return;
    }

    if (layout_.new_ws_zone_rect.contains(px, py)) {
        state_.drop_kind = DropKind::MoveNewWorkspace;
        queue_redraw();
        return;
    }

    bool drag_is_float = state_.drag_win.floating || state_.drag_win.in_scratchpad;

    if (mode_ == ViewMode::Topology) {
        if (const WorkspaceBox* wb = hit_test_workspace(layout_, px, py, state_.scroll_y)) {
            if (wb->tiles.empty() && wb->groups.empty()) {
                if (wb->ws.name != state_.drag_win.workspace_name) {
                    state_.drop_kind = DropKind::MoveWorkspace;
                    state_.drop_ws_name = wb->ws.name;
                }
            } else if (const TileBox* target = hit_test_tile(layout_, px, py, state_.scroll_y)) {
                if (target->is_tab_item) {
                    if (target->win.group_id != 0 &&
                        target->win.group_id == state_.drag_win.group_id) {
                        if (target->win.con_id != state_.drag_win.con_id && !drag_is_float) {
                            state_.drop_kind = DropKind::MoveWorkspace;
                            state_.drop_ws_name = wb->ws.name;
                            state_.drop_target_con_id = target->win.con_id;
                            state_.drop_group_id = target->win.group_id;
                            state_.drop_reorder_tab = true;
                            double ry = target->rect.y - state_.scroll_y;
                            if (target->win.container_kind == ContainerKind::Stacked) {
                                double uy = (py - ry) / std::max(1.0, target->rect.h);
                                state_.drop_edge = (uy < 0.5) ? DropEdge::Top : DropEdge::Bottom;
                            } else {
                                double ux = (px - target->rect.x) / std::max(1.0, target->rect.w);
                                state_.drop_edge = (ux < 0.5) ? DropEdge::Left : DropEdge::Right;
                            }
                        }
                    } else if (const ContainerGroupBox* grp =
                                   find_group_in_ws(*wb, target->win.group_id)) {
                        const TileBox* ins = pick_group_insert_target(*grp, target);
                        state_.drop_kind = DropKind::MoveWorkspace;
                        state_.drop_ws_name = wb->ws.name;
                        if (!drag_is_float && ins) {
                            state_.drop_group_id = grp->group_id;
                            state_.drop_target_con_id = ins->win.con_id;
                            state_.drop_edge = DropEdge::IntoGroup;
                        }
                    }
                } else if (!target->is_scratchpad_chip && target->win.con_id != state_.drag_win.con_id) {
                    state_.drop_kind = DropKind::MoveWorkspace;
                    state_.drop_ws_name = wb->ws.name;
                    if (!drag_is_float && !target->win.floating) {
                        state_.drop_target_con_id = target->win.con_id;
                        state_.drop_edge =
                            compute_drop_edge_rect(target->rect, px, py, state_.scroll_y);
                    }
                }
            } else if (const ContainerGroupBox* grp =
                           hit_test_container_group(layout_, px, py, state_.scroll_y)) {
                if (state_.drag_win.group_id == grp->group_id && grp->group_id != 0) {
                    // Dragging a tab over its own preview area cancels cleanly
                } else {
                    const TileBox* disp = resolve_group_displayed_tab(*grp, state_);
                    state_.drop_kind = DropKind::MoveWorkspace;
                    state_.drop_ws_name = wb->ws.name;
                    if (!drag_is_float && disp) {
                        DropEdge ge = compute_group_or_edge_drop(*grp, px, py, state_.scroll_y);
                        state_.drop_group_id = grp->group_id;
                        state_.drop_edge = ge;
                        if (ge == DropEdge::IntoGroup) {
                            const TileBox* ins = pick_group_insert_target(*grp, disp);
                            state_.drop_target_con_id = ins ? ins->win.con_id : disp->win.con_id;
                        } else {
                            state_.drop_target_con_id = disp->win.con_id;
                        }
                    }
                }
            } else if (wb->ws.name != state_.drag_win.workspace_name) {
                state_.drop_kind = DropKind::MoveWorkspace;
                state_.drop_ws_name = wb->ws.name;
                if (!drag_is_float) {
                    int64_t fcon = wb->ws.focused_con_id;
                    int64_t join_con = 0;
                    int64_t join_grp = 0;
                    if (fcon != 0) {
                        for (const auto& grp : wb->groups) {
                            for (const auto& tb : grp.tab_tiles) {
                                if (tb.win.con_id == fcon) {
                                    const TileBox* ins = pick_group_insert_target(grp, &tb);
                                    join_con = ins ? ins->win.con_id : tb.win.con_id;
                                    join_grp = grp.group_id;
                                    break;
                                }
                            }
                            if (join_con != 0) break;
                        }
                        if (join_con == 0) {
                            for (const auto& tb : wb->tiles) {
                                if (!tb.win.floating && tb.win.con_id == fcon) {
                                    join_con = tb.win.con_id;
                                    break;
                                }
                            }
                        }
                    }
                    if (join_con == 0 && !wb->groups.empty()) {
                        const auto& grp = wb->groups.front();
                        const TileBox* disp = resolve_group_displayed_tab(grp, state_);
                        const TileBox* ins = pick_group_insert_target(grp, disp);
                        if (ins) {
                            join_con = ins->win.con_id;
                            join_grp = grp.group_id;
                        }
                    }
                    if (join_con == 0) {
                        for (const auto& tb : wb->tiles) {
                            if (!tb.win.floating) {
                                join_con = tb.win.con_id;
                                break;
                            }
                        }
                    }
                    if (join_con != 0) {
                        state_.drop_target_con_id = join_con;
                        state_.drop_group_id = join_grp;
                        state_.drop_edge = DropEdge::IntoGroup;
                    }
                }
            }
        }
    } else if (const TileBox* target = hit_test_tile(layout_, px, py, state_.scroll_y)) {
        if (!target->is_scratchpad_chip && target->win.con_id != state_.drag_win.con_id) {
            if (!drag_is_float && !target->win.floating) {
                state_.drop_kind = DropKind::MoveWorkspace;
                state_.drop_ws_name = target->win.workspace_name;
                bool is_group_tile = (target->win.container_kind == ContainerKind::Tabbed ||
                                      target->win.container_kind == ContainerKind::Stacked) &&
                                     target->win.group_id != 0;
                double rx = std::clamp((px - target->rect.x) / std::max(1.0, target->rect.w), 0.0, 1.0);
                double ry = std::clamp((py - (target->rect.y - state_.scroll_y)) / std::max(1.0, target->rect.h),
                                       0.0, 1.0);
                if (is_group_tile && rx >= 0.18 && rx <= 0.82 && ry >= 0.18 && ry <= 0.82) {
                    int64_t join_con = target->win.con_id;
                    if (target->win.parent_con_id != target->win.group_id) {
                        for (const auto& ws : snap_.workspaces) {
                            if (ws.name != target->win.workspace_name) continue;
                            for (const auto& w : ws.tiled_windows) {
                                if (w.group_id == target->win.group_id &&
                                    w.parent_con_id == target->win.group_id) {
                                    join_con = w.con_id;
                                    break;
                                }
                            }
                        }
                    }
                    state_.drop_target_con_id = join_con;
                    state_.drop_group_id = target->win.group_id;
                    state_.drop_edge = DropEdge::IntoGroup;
                } else {
                    state_.drop_target_con_id = target->win.con_id;
                    state_.drop_edge = compute_drop_edge_rect(target->rect, px, py, state_.scroll_y);
                }
            } else if (target->win.workspace_name != state_.drag_win.workspace_name) {
                state_.drop_kind = DropKind::MoveWorkspace;
                state_.drop_ws_name = target->win.workspace_name;
            }
        }
    }

    queue_redraw();
}

void OverviewApp::position_window_relative(int64_t drag_id,
                                           int64_t target_id,
                                           const std::string& ws_name,
                                           DropEdge edge,
                                           bool reorder_tab) {
    if (drag_id == 0 || target_id == 0 || edge == DropEdge::Unset) return;

    auto find_in_ws = [&](const DesktopSnapshot& s, int64_t cid) -> const WindowInfo* {
        for (const auto& ws : s.workspaces) {
            if (ws.name != ws_name) continue;
            for (const auto& w : ws.tiled_windows) {
                if (w.con_id == cid) return &w;
            }
        }
        return nullptr;
    };

    if (reorder_tab) {
        int prev_idx = -1;
        for (int step = 0; step < 12; ++step) {
            DesktopSnapshot cur;
            if (!i3_.fetch_snapshot(cur, own_xid_)) break;
            const WindowInfo* d = find_in_ws(cur, drag_id);
            const WindowInfo* t = find_in_ws(cur, target_id);
            if (!d || !t || d->group_id == 0 || d->group_id != t->group_id) break;
            if (prev_idx >= 0 && d->group_index == prev_idx) break;
            prev_idx = d->group_index;

            bool stacked = (d->container_kind == ContainerKind::Stacked);
            bool want_before = (edge == DropEdge::Left || edge == DropEdge::Top);
            std::string dir;
            if (want_before) {
                if (d->group_index > t->group_index) {
                    dir = stacked ? "up" : "left";
                } else if (t->group_index - d->group_index > 1) {
                    dir = stacked ? "down" : "right";
                }
            } else {
                if (d->group_index < t->group_index) {
                    dir = stacked ? "down" : "right";
                } else if (d->group_index - t->group_index > 1) {
                    dir = stacked ? "up" : "left";
                }
            }
            if (dir.empty()) break;

            char cmd[160];
            std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] move %s",
                          static_cast<long long>(drag_id), dir.c_str());
            std::string err;
            bool ok = i3_.run_command(cmd, &err);
            log_msg("drag_tab_step %d '%s' -> %s (%s)", step, cmd, ok ? "ok" : "FAIL", err.c_str());
            if (!ok) break;
        }
        return;
    }

    std::string prev_dir;
    Rect prev_rect{};
    int64_t prev_group_id = -1;
    int prev_group_index = -1;
    bool has_prev_state = false;

    for (int step = 0; step < 8; ++step) {
        DesktopSnapshot cur;
        if (!i3_.fetch_snapshot(cur, own_xid_)) break;
        const WindowInfo* d = find_in_ws(cur, drag_id);
        const WindowInfo* t = find_in_ws(cur, target_id);
        if (!d || !t) break;

        if (has_prev_state &&
            d->group_id == prev_group_id &&
            d->group_index == prev_group_index) {
            double diff = std::abs(d->norm_rect.x - prev_rect.x) +
                          std::abs(d->norm_rect.y - prev_rect.y) +
                          std::abs(d->norm_rect.w - prev_rect.w) +
                          std::abs(d->norm_rect.h - prev_rect.h);
            if (diff < 0.002) break;
        }
        prev_rect = d->norm_rect;
        prev_group_id = d->group_id;
        prev_group_index = d->group_index;
        has_prev_state = true;

        double dcx = d->norm_rect.x + d->norm_rect.w * 0.5;
        double dcy = d->norm_rect.y + d->norm_rect.h * 0.5;
        double tcx = t->norm_rect.x + t->norm_rect.w * 0.5;
        double tcy = t->norm_rect.y + t->norm_rect.h * 0.5;

        auto has_between_h = [&](double left_x, double right_x, double ref_y) -> bool {
            for (const auto& ws : cur.workspaces) {
                if (ws.name != ws_name) continue;
                for (const auto& w : ws.tiled_windows) {
                    if (w.con_id == drag_id || w.con_id == target_id) continue;
                    if (w.container_kind != ContainerKind::Normal) continue;
                    double wy = w.norm_rect.y + w.norm_rect.h * 0.5;
                    if (std::abs(wy - ref_y) < 0.35 &&
                        w.norm_rect.x >= left_x - 0.02 &&
                        w.norm_rect.x + w.norm_rect.w <= right_x + 0.02) {
                        return true;
                    }
                }
            }
            return false;
        };

        auto has_between_v = [&](double top_y, double bot_y, double ref_x) -> bool {
            for (const auto& ws : cur.workspaces) {
                if (ws.name != ws_name) continue;
                for (const auto& w : ws.tiled_windows) {
                    if (w.con_id == drag_id || w.con_id == target_id) continue;
                    if (w.container_kind != ContainerKind::Normal) continue;
                    double wx = w.norm_rect.x + w.norm_rect.w * 0.5;
                    if (std::abs(wx - ref_x) < 0.35 &&
                        w.norm_rect.y >= top_y - 0.02 &&
                        w.norm_rect.y + w.norm_rect.h <= bot_y + 0.02) {
                        return true;
                    }
                }
            }
            return false;
        };

        std::string dir;
        if (edge == DropEdge::Left) {
            if (dcx > tcx - 0.005) {
                dir = "left";
            } else if (d->norm_rect.x + d->norm_rect.w < t->norm_rect.x - 0.03 &&
                       has_between_h(d->norm_rect.x + d->norm_rect.w, t->norm_rect.x, tcy)) {
                dir = "right";
            }
        } else if (edge == DropEdge::Right) {
            if (dcx < tcx + 0.005) {
                dir = "right";
            } else if (d->norm_rect.x > t->norm_rect.x + t->norm_rect.w + 0.03 &&
                       has_between_h(t->norm_rect.x + t->norm_rect.w, d->norm_rect.x, tcy)) {
                dir = "left";
            }
        } else if (edge == DropEdge::Top) {
            if (dcy > tcy - 0.005 || std::abs(d->norm_rect.y - t->norm_rect.y) < 0.02) {
                dir = "up";
            } else if (d->norm_rect.y + d->norm_rect.h < t->norm_rect.y - 0.03 &&
                       has_between_v(d->norm_rect.y + d->norm_rect.h, t->norm_rect.y, tcx)) {
                dir = "down";
            }
        } else if (edge == DropEdge::Bottom) {
            if (dcy < tcy + 0.005 || std::abs(d->norm_rect.y - t->norm_rect.y) < 0.02) {
                dir = "down";
            } else if (d->norm_rect.y > t->norm_rect.y + t->norm_rect.h + 0.03 &&
                       has_between_v(t->norm_rect.y + t->norm_rect.h, d->norm_rect.y, tcx)) {
                dir = "up";
            }
        }

        if (dir.empty()) break;
        if ((prev_dir == "left" && dir == "right") || (prev_dir == "right" && dir == "left") ||
            (prev_dir == "up" && dir == "down") || (prev_dir == "down" && dir == "up")) {
            break;
        }
        prev_dir = dir;

        char cmd[160];
        std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] move %s",
                      static_cast<long long>(drag_id), dir.c_str());
        std::string err;
        bool ok = i3_.run_command(cmd, &err);
        log_msg("drag_pos_step %d '%s' -> %s (%s)", step, cmd, ok ? "ok" : "FAIL", err.c_str());
        if (!ok) break;
    }
}

void OverviewApp::finish_drag() {
    char cmd[512];
    bool ran = false;
    std::string err;

    int64_t drag_id = state_.drag_win.con_id;
    std::string src_ws = state_.drag_win.workspace_name;
    bool drag_is_float = state_.drag_win.floating || state_.drag_win.in_scratchpad;
    bool drag_fullscreen = state_.drag_win.fullscreen;
    DropKind kind = state_.drop_kind;
    std::string dst_ws = state_.drop_ws_name;
    int64_t target_id = state_.drop_target_con_id;
    bool reorder_tab = state_.drop_reorder_tab;
    DropEdge edge = state_.drop_edge;

    state_.dragging = false;
    state_.drop_kind = DropKind::Idle;
    state_.drop_ws_name.clear();
    state_.drop_target_con_id = 0;
    state_.drop_group_id = 0;
    state_.drop_reorder_tab = false;
    state_.drop_edge = DropEdge::Unset;

    if (kind == DropKind::MoveWorkspace && !dst_ws.empty()) {
        if (!drag_is_float && !drag_fullscreen && target_id > 0 && target_id != drag_id &&
            edge == DropEdge::IntoGroup) {
            std::snprintf(cmd, sizeof(cmd),
                          "[con_id=%lld] mark --add __i3tv_drop; "
                          "[con_id=%lld] move container to mark __i3tv_drop; "
                          "[con_mark=\"^__i3tv_drop$\"] unmark __i3tv_drop",
                          static_cast<long long>(target_id),
                          static_cast<long long>(drag_id));
            ran = i3_.run_command(cmd, &err);
            log_msg("drag_into_group '%s' -> %s (%s)", cmd, ran ? "ok" : "FAIL", err.c_str());
            if (!ran) {
                i3_.run_command("[con_mark=\"^__i3tv_drop$\"] unmark __i3tv_drop");
                if (dst_ws != src_ws) {
                    std::string ws_esc = escape_i3_arg(dst_ws);
                    std::snprintf(cmd, sizeof(cmd),
                                  "[con_id=%lld] move container to --no-auto-back-and-forth workspace \"%s\"",
                                  static_cast<long long>(drag_id), ws_esc.c_str());
                    ran = i3_.run_command(cmd, &err);
                    log_msg("drag_into_group_fallback '%s' -> %s (%s)",
                            cmd, ran ? "ok" : "FAIL", err.c_str());
                }
            }
        } else {
            if (dst_ws != src_ws) {
                std::string ws_esc = escape_i3_arg(dst_ws);
                std::snprintf(cmd, sizeof(cmd),
                              "[con_id=%lld] move container to --no-auto-back-and-forth workspace \"%s\"",
                              static_cast<long long>(drag_id), ws_esc.c_str());
                ran = i3_.run_command(cmd, &err);
                log_msg("drag_move '%s' -> %s (%s)", cmd, ran ? "ok" : "FAIL", err.c_str());
            } else {
                ran = true;
            }
            if (ran && !drag_is_float && !drag_fullscreen && target_id != 0 &&
                edge != DropEdge::Unset && edge != DropEdge::IntoGroup) {
                position_window_relative(drag_id, target_id, dst_ws, edge, reorder_tab);
            }
        }
    } else if (kind == DropKind::MoveScratchpad) {
        std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] move scratchpad",
                      static_cast<long long>(drag_id));
        ran = i3_.run_command(cmd, &err);
        log_msg("drag_scratchpad '%s' -> %s (%s)", cmd, ran ? "ok" : "FAIL", err.c_str());
    } else if (kind == DropKind::MoveNewWorkspace) {
        std::snprintf(cmd, sizeof(cmd),
                      "[con_id=%lld] move container to --no-auto-back-and-forth workspace number %d",
                      static_cast<long long>(drag_id),
                      snap_.next_free_ws_num);
        ran = i3_.run_command(cmd, &err);
        log_msg("drag_new_ws '%s' -> %s (%s)", cmd, ran ? "ok" : "FAIL", err.c_str());
    }

    if (ran) {
        refresh_snapshot(false);
        queue_redraw();
        schedule_refresh(45);
        schedule_live_capture();
    } else {
        queue_redraw();
    }
}

void OverviewApp::execute_menu_action(const MenuItemHit& item) {
    WindowInfo target = state_.menu.target;
    state_.menu.open = false;

    char cmd[512];
    switch (item.action) {
        case MenuAction::Focus:
            focus_window_and_hide(target);
            return;
        case MenuAction::ToggleFloating:
            std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] floating toggle",
                          static_cast<long long>(target.con_id));
            i3_.run_command(cmd);
            refresh_snapshot(false);
            queue_redraw();
            schedule_refresh(45);
            schedule_live_capture();
            return;
        case MenuAction::ToggleSticky:
            std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] sticky toggle",
                          static_cast<long long>(target.con_id));
            i3_.run_command(cmd);
            refresh_snapshot(false);
            queue_redraw();
            schedule_refresh(45);
            return;
        case MenuAction::ToggleFullscreen:
            std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] fullscreen toggle",
                          static_cast<long long>(target.con_id));
            i3_.run_command(cmd);
            refresh_snapshot(false);
            queue_redraw();
            schedule_refresh(45);
            schedule_live_capture();
            return;
        case MenuAction::ToggleScratchpad:
            if (target.in_scratchpad) {
                std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] scratchpad show",
                              static_cast<long long>(target.con_id));
            } else {
                std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] move scratchpad",
                              static_cast<long long>(target.con_id));
            }
            i3_.run_command(cmd);
            refresh_snapshot(false);
            queue_redraw();
            schedule_refresh(45);
            schedule_live_capture();
            return;
        case MenuAction::MoveWorkspace: {
            std::string esc = escape_i3_arg(item.workspace_arg);
            std::snprintf(cmd, sizeof(cmd),
                          "[con_id=%lld] move container to --no-auto-back-and-forth workspace \"%s\"",
                          static_cast<long long>(target.con_id), esc.c_str());
            i3_.run_command(cmd);
            refresh_snapshot(false);
            queue_redraw();
            schedule_refresh(45);
            schedule_live_capture();
            return;
        }
        case MenuAction::MoveNewWorkspace:
            std::snprintf(cmd, sizeof(cmd),
                          "[con_id=%lld] move container to --no-auto-back-and-forth workspace number %s",
                          static_cast<long long>(target.con_id),
                          item.workspace_arg.c_str());
            i3_.run_command(cmd);
            refresh_snapshot(false);
            queue_redraw();
            schedule_refresh(45);
            schedule_live_capture();
            return;
        case MenuAction::CloseWindow:
            std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] kill",
                          static_cast<long long>(target.con_id));
            i3_.run_command(cmd);
            schedule_refresh(50);
            schedule_live_capture();
            return;
        case MenuAction::Noop:
            break;
    }
    queue_redraw();
}

gboolean OverviewApp::on_draw(GtkWidget* /*widget*/, cairo_t* cr, gpointer data) {
    auto* self = static_cast<OverviewApp*>(data);
    render_overview(cr, self->cfg_, self->snap_, self->layout_, self->state_, self->cache_);
    return TRUE;
}

gboolean OverviewApp::on_button_press(GtkWidget* /*widget*/, GdkEventButton* ev, gpointer data) {
    if (ev->type != GDK_BUTTON_PRESS) return TRUE;
    auto* self = static_cast<OverviewApp*>(data);
    double px = ev->x;
    double py = ev->y;

    // Context menu active: handle menu click or dismiss
    if (self->state_.menu.open) {
        if (ev->button == 1) {
            for (const auto& item : self->state_.menu.items) {
                if (item.rect.contains(px, py)) {
                    self->execute_menu_action(item);
                    return TRUE;
                }
            }
        }
        self->state_.menu.open = false;
        self->queue_redraw();
        if (ev->button != 3) return TRUE;
    }

    const TileBox* tile = hit_test_tile(self->layout_, px, py, self->state_.scroll_y);
    const ContainerGroupBox* grp =
        hit_test_container_group(self->layout_, px, py, self->state_.scroll_y);
    const TileBox* preview_disp =
        (!tile && grp) ? resolve_group_displayed_tab(*grp, self->state_) : nullptr;

    log_msg("button_press btn=%u at (%.1f, %.1f) hit_tile=%lld hit_group=%lld",
            ev->button, px, py,
            tile ? static_cast<long long>(tile->win.con_id)
                 : (preview_disp ? static_cast<long long>(preview_disp->win.con_id) : 0LL),
            grp ? static_cast<long long>(grp->group_id) : 0LL);

    if (ev->button == 1) {
        if (tile) {
            if (!tile->is_scratchpad_chip &&
                tile->close_btn_rect.w > 0.0 &&
                hit_test_close_btn(*tile, px, py, self->state_.scroll_y)) {
                char cmd[128];
                std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] kill",
                              static_cast<long long>(tile->win.con_id));
                self->i3_.run_command(cmd);
                self->schedule_refresh(50);
                self->schedule_live_capture();
                return TRUE;
            }
            self->left_pressed_ = true;
            self->press_x_ = px;
            self->press_y_ = py;
            self->pressed_win_ = tile->win;
            if (tile->is_tab_item && grp) {
                self->pressed_win_rect_ = grp->preview_rect;
                self->pressed_win_rect_.y -= self->state_.scroll_y;
            } else {
                self->pressed_win_rect_ = tile->rect;
                if (!tile->is_scratchpad_chip) {
                    self->pressed_win_rect_.y -= self->state_.scroll_y;
                }
            }
            self->pressed_in_chip_ = tile->is_scratchpad_chip;
            return TRUE;
        }
        if (grp && preview_disp) {
            Rect pcb = grp->preview_close_btn_rect;
            pcb.y -= self->state_.scroll_y;
            if (pcb.contains(px, py)) {
                char cmd[128];
                std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] kill",
                              static_cast<long long>(preview_disp->win.con_id));
                self->i3_.run_command(cmd);
                self->schedule_refresh(50);
                self->schedule_live_capture();
                return TRUE;
            }
            self->left_pressed_ = true;
            self->press_x_ = px;
            self->press_y_ = py;
            self->pressed_win_ = preview_disp->win;
            self->pressed_win_rect_ = grp->preview_rect;
            self->pressed_win_rect_.y -= self->state_.scroll_y;
            self->pressed_in_chip_ = false;
            return TRUE;
        }

        if (self->layout_.mode_topology_rect.contains(px, py)) {
            if (self->mode_ != ViewMode::Topology) {
                self->mode_ = ViewMode::Topology;
                self->state_.scroll_y = 0.0;
                self->relayout();
                self->queue_redraw();
            }
            return TRUE;
        }
        if (self->layout_.mode_grid_rect.contains(px, py)) {
            if (self->mode_ != ViewMode::Grid) {
                self->mode_ = ViewMode::Grid;
                self->state_.scroll_y = 0.0;
                self->relayout();
                self->queue_redraw();
            }
            return TRUE;
        }
        if (self->layout_.new_ws_zone_rect.contains(px, py)) {
            self->switch_workspace_and_hide(std::to_string(self->snap_.next_free_ws_num));
            return TRUE;
        }
        if (const WorkspaceBox* wb =
                hit_test_workspace_header(self->layout_, px, py, self->state_.scroll_y)) {
            self->switch_workspace_and_hide(wb->ws.name);
            return TRUE;
        }

        // Clicking empty canvas inside a workspace switches to it; clicking backdrop dismisses
        if (const WorkspaceBox* wb =
                hit_test_workspace(self->layout_, px, py, self->state_.scroll_y)) {
            if (wb->tiles.empty() && wb->groups.empty()) {
                self->switch_workspace_and_hide(wb->ws.name);
                return TRUE;
            }
        }
        self->hide();
        return TRUE;
    }

    const WindowInfo* target_win = tile ? &tile->win : (preview_disp ? &preview_disp->win : nullptr);
    if (ev->button == 2 && target_win) {
        char cmd[128];
        std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] kill",
                      static_cast<long long>(target_win->con_id));
        self->i3_.run_command(cmd);
        self->schedule_refresh(50);
        self->schedule_live_capture();
        return TRUE;
    }

    if (ev->button == 3 && target_win) {
        build_context_menu(self->state_.menu, self->snap_, *target_win, px, py,
                           self->layout_.width, self->layout_.height,
                           self->layout_.ui_scale);
        self->queue_redraw();
        return TRUE;
    }

    return TRUE;
}

gboolean OverviewApp::on_button_release(GtkWidget* /*widget*/, GdkEventButton* ev, gpointer data) {
    auto* self = static_cast<OverviewApp*>(data);
    if (ev->button == 1 && self->left_pressed_) {
        self->left_pressed_ = false;
        log_msg("button_release btn=%u dragging=%d", ev->button, self->state_.dragging ? 1 : 0);
        if (self->state_.dragging) {
            self->finish_drag();
        } else {
            self->focus_window_and_hide(self->pressed_win_);
        }
    }
    return TRUE;
}

gboolean OverviewApp::on_motion(GtkWidget* /*widget*/, GdkEventMotion* ev, gpointer data) {
    auto* self = static_cast<OverviewApp*>(data);
    double px = ev->x;
    double py = ev->y;

    if (self->left_pressed_) {
        if (!self->state_.dragging) {
            double dx = px - self->press_x_;
            double dy = py - self->press_y_;
            double thresh = 14.0 * self->layout_.ui_scale;
            if ((dx * dx + dy * dy) >= thresh * thresh) {
                self->state_.dragging = true;
                self->state_.drag_win = self->pressed_win_;
                self->state_.drag_source_rect = self->pressed_win_rect_;
            }
        }
        if (self->state_.dragging) {
            self->update_drag(px, py);
            return TRUE;
        }
    }

    self->update_hover(px, py);
    return TRUE;
}

gboolean OverviewApp::on_scroll(GtkWidget* /*widget*/, GdkEventScroll* ev, gpointer data) {
    auto* self = static_cast<OverviewApp*>(data);
    if (self->layout_.max_scroll <= 0.5) return TRUE;

    double step = 48.0 * self->layout_.ui_scale;
    double delta = 0.0;
    if (ev->direction == GDK_SCROLL_UP) delta = -step;
    else if (ev->direction == GDK_SCROLL_DOWN) delta = step;
    else if (ev->direction == GDK_SCROLL_SMOOTH) {
        double dx = 0.0, dy = 0.0;
        gdk_event_get_scroll_deltas(reinterpret_cast<const GdkEvent*>(ev), &dx, &dy);
        delta = dy * step;
    }

    double next = std::clamp(self->state_.scroll_y + delta, 0.0, self->layout_.max_scroll);
    if (std::abs(next - self->state_.scroll_y) > 0.1) {
        self->state_.scroll_y = next;
        self->queue_redraw();
    }
    return TRUE;
}

gboolean OverviewApp::on_key_press(GtkWidget* /*widget*/, GdkEventKey* ev, gpointer data) {
    auto* self = static_cast<OverviewApp*>(data);
    guint kv = ev->keyval;
    bool ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
    bool alt = (ev->state & GDK_MOD1_MASK) != 0;

    if (kv == GDK_KEY_Escape) {
        if (self->state_.menu.open) {
            self->state_.menu.open = false;
            self->queue_redraw();
        } else if (!self->state_.filter_query.empty()) {
            self->state_.filter_query.clear();
            self->ensure_selection_valid();
            self->queue_redraw();
        } else {
            self->hide();
        }
        return TRUE;
    }

    if (kv == GDK_KEY_Tab || kv == GDK_KEY_ISO_Left_Tab) {
        self->mode_ = (self->mode_ == ViewMode::Topology) ? ViewMode::Grid : ViewMode::Topology;
        self->state_.scroll_y = 0.0;
        self->relayout();
        self->queue_redraw();
        return TRUE;
    }

    if (kv == GDK_KEY_Return || kv == GDK_KEY_KP_Enter) {
        for (const auto* tb : self->layout_.all_tiles) {
            if (tb->win.con_id == self->state_.selected_con_id &&
                matches_filter(tb->win, self->state_.filter_query)) {
                self->focus_window_and_hide(tb->win);
                return TRUE;
            }
        }
        return TRUE;
    }

    if (kv == GDK_KEY_Delete || (ctrl && (kv == GDK_KEY_w || kv == GDK_KEY_W))) {
        if (self->state_.selected_con_id != 0) {
            char cmd[128];
            std::snprintf(cmd, sizeof(cmd), "[con_id=%lld] kill",
                          static_cast<long long>(self->state_.selected_con_id));
            self->i3_.run_command(cmd);
            self->schedule_refresh(50);
            self->schedule_live_capture();
        }
        return TRUE;
    }

    if (kv == GDK_KEY_Left || (ctrl && (kv == GDK_KEY_h || kv == GDK_KEY_H))) {
        self->move_selection_spatial(-1, 0);
        return TRUE;
    }
    if (kv == GDK_KEY_Right || (ctrl && (kv == GDK_KEY_l || kv == GDK_KEY_L))) {
        self->move_selection_spatial(1, 0);
        return TRUE;
    }
    if (kv == GDK_KEY_Up || (ctrl && (kv == GDK_KEY_k || kv == GDK_KEY_K))) {
        self->move_selection_spatial(0, -1);
        return TRUE;
    }
    if (kv == GDK_KEY_Down || (ctrl && (kv == GDK_KEY_j || kv == GDK_KEY_J))) {
        self->move_selection_spatial(0, 1);
        return TRUE;
    }

    if (kv == GDK_KEY_BackSpace) {
        if (!self->state_.filter_query.empty()) {
            pop_last_utf8_char(self->state_.filter_query);
            self->ensure_selection_valid();
            self->queue_redraw();
        }
        return TRUE;
    }

    if (!ctrl && !alt) {
        uint32_t cp = gdk_keyval_to_unicode(kv);
        if (cp >= 0x20) {
            self->state_.filter_query += utf32_to_utf8(cp);
            self->ensure_selection_valid();
            self->queue_redraw();
            return TRUE;
        }
    }

    return TRUE;
}

}  // namespace i3tv
