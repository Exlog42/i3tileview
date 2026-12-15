#pragma once

#include "capture.hpp"
#include "config.hpp"
#include "i3_ipc.hpp"
#include "layout.hpp"
#include "model.hpp"
#include "renderer.hpp"

#include <functional>
#include <gtk/gtk.h>
#include <string>

namespace i3tv {

class OverviewApp {
public:
    OverviewApp(const Config& cfg, bool daemon_mode);
    ~OverviewApp();

    OverviewApp(const OverviewApp&) = delete;
    OverviewApp& operator=(const OverviewApp&) = delete;

    bool init();
    void shutdown();

    void show();
    void hide();
    void toggle();
    bool is_visible() const { return visible_; }

    size_t cached_thumbnails() const { return cache_.cached_count(); }

    void set_on_hide_callback(std::function<void()> cb) { on_hide_cb_ = std::move(cb); }

private:
    Config cfg_;
    bool daemon_mode_ = false;
    bool visible_ = false;

    I3Client i3_;
    I3EventStream events_;
    WindowCaptureCache cache_;

    GtkWidget* window_ = nullptr;
    GtkWidget* area_ = nullptr;
    uint32_t own_xid_ = 0;

    DesktopSnapshot snap_;
    ViewMode mode_ = ViewMode::Topology;
    LayoutResult layout_;
    RenderState state_;
    double dpi_ = 96.0;

    // Pointer tracking
    bool left_pressed_ = false;
    double press_x_ = 0.0;
    double press_y_ = 0.0;
    WindowInfo pressed_win_;
    Rect pressed_win_rect_;
    bool pressed_in_chip_ = false;

    // Timers / watches
    unsigned int event_watch_id_ = 0;
    unsigned int periodic_timer_id_ = 0;
    unsigned int debounce_capture_id_ = 0;
    unsigned int secondary_capture_id_ = 0;
    unsigned int visible_capture_id_ = 0;
    unsigned int visible_capture_followup_id_ = 0;
    unsigned int refresh_timer_id_ = 0;
    unsigned int deferred_cmd_id_ = 0;
    unsigned int grab_retry_id_ = 0;
    unsigned int reconnect_id_ = 0;
    int grab_retries_ = 0;

    std::function<void()> on_hide_cb_;

    void refresh_snapshot(bool capture_now);
    void relayout();
    void queue_redraw();
    void schedule_refresh(int delay_ms = 60);
    void schedule_live_capture();
    void schedule_i3_command(const std::string& primary_cmd,
                             const std::string& fallback_cmd = "");

    bool try_grab_keyboard();
    void ungrab_keyboard();

    void setup_event_stream();
    void handle_i3_events();

    void update_hover(double px, double py);
    void update_drag(double px, double py);
    void finish_drag();
    void position_window_relative(int64_t drag_id,
                                  int64_t target_id,
                                  const std::string& ws_name,
                                  DropEdge edge,
                                  bool reorder_tab);
    void execute_menu_action(const MenuItemHit& item);
    void focus_window_and_hide(WindowInfo win);
    void switch_workspace_and_hide(std::string ws_name);
    void move_selection_spatial(int dx, int dy);
    void ensure_selection_valid();

    static gboolean on_draw(GtkWidget* widget, cairo_t* cr, gpointer data);
    static gboolean on_button_press(GtkWidget* widget, GdkEventButton* ev, gpointer data);
    static gboolean on_button_release(GtkWidget* widget, GdkEventButton* ev, gpointer data);
    static gboolean on_motion(GtkWidget* widget, GdkEventMotion* ev, gpointer data);
    static gboolean on_scroll(GtkWidget* widget, GdkEventScroll* ev, gpointer data);
    static gboolean on_key_press(GtkWidget* widget, GdkEventKey* ev, gpointer data);
    static gboolean on_i3_event_fd(int fd, GIOCondition cond, gpointer data);
    static gboolean on_periodic_capture(gpointer data);
};

}  // namespace i3tv
