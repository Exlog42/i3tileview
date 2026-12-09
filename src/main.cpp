#include "capture.hpp"
#include "config.hpp"
#include "ctl_socket.hpp"
#include "i3_ipc.hpp"
#include "layout.hpp"
#include "model.hpp"
#include "overlay.hpp"
#include "renderer.hpp"

#include <cairo/cairo.h>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <gtk/gtk.h>
#include <string>

namespace {

GMainLoop* g_main_loop = nullptr;

void on_signal(int /*sig*/) {
    if (g_main_loop && g_main_loop_is_running(g_main_loop)) {
        g_main_loop_quit(g_main_loop);
    }
}

void print_usage(const char* prog) {
    std::printf(
        "Usage: %s [OPTION]\n"
        "\n"
        "Restrained window overview and mouse management tool for i3wm.\n"
        "\n"
        "Options:\n"
        "  -d, --daemon          Run background daemon (i3 event listener + thumbnail cache)\n"
        "  -t, --toggle          Toggle overlay on running daemon, or launch once (default)\n"
        "      --show            Show overlay on running daemon\n"
        "      --hide            Hide overlay on running daemon\n"
        "      --status          Print running daemon status\n"
        "      --quit            Stop running daemon\n"
        "      --config <path>   Use custom INI configuration file\n"
        "      --self-test       Verify live i3 IPC, monitor geometry, and X11 capture\n"
        "      --dump-png <path> Render current overview to PNG and exit\n"
        "  -h, --help            Show this help\n"
        "  -v, --version         Show version\n",
        prog);
}

int run_self_test(const i3tv::Config& cfg) {
    i3tv::I3Client i3;
    if (!i3.connect()) {
        std::fprintf(stderr, "self-test FAILED: cannot connect to i3 IPC\n");
        return 1;
    }

    i3tv::DesktopSnapshot snap;
    if (!i3.fetch_snapshot(snap)) {
        std::fprintf(stderr, "self-test FAILED: failed to fetch i3 snapshot\n");
        return 1;
    }

    i3tv::WindowCaptureCache cache;
    bool x_ok = cache.init();
    i3tv::CaptureStats stats;
    if (x_ok && cfg.enable_thumbnails) {
        stats = cache.capture_visible(snap, cfg.thumb_max_size);
    }

    std::printf("i3tileview self-test OK\n");
    std::printf("  focused_output : %s (%.0fx%.0f+%.0f+%.0f)\n",
                snap.focused_output.c_str(),
                snap.focused_output_rect.w, snap.focused_output_rect.h,
                snap.focused_output_rect.x, snap.focused_output_rect.y);
    std::printf("  outputs        : %zu\n", snap.outputs.size());
    std::printf("  workspaces     : %zu\n", snap.workspaces.size());
    std::printf("  windows        : %d (scratchpad: %zu)\n",
                snap.total_window_count(), snap.scratchpad_windows.size());
    std::printf("  x11_composite  : %s\n", cache.has_composite() ? "yes" : "no");
    std::printf("  thumbnails     : %d captured, %d skipped in %.1f ms\n",
                stats.captured, stats.skipped, stats.elapsed_ms);
    return 0;
}

int run_dump_png(const i3tv::Config& cfg, const std::string& out_path) {
    i3tv::I3Client i3;
    if (!i3.connect()) {
        std::fprintf(stderr, "dump-png FAILED: cannot connect to i3 IPC\n");
        return 1;
    }

    i3tv::DesktopSnapshot snap;
    if (!i3.fetch_snapshot(snap)) {
        std::fprintf(stderr, "dump-png FAILED: cannot fetch i3 snapshot\n");
        return 1;
    }

    i3tv::WindowCaptureCache cache;
    cache.init();
    if (cfg.enable_thumbnails) {
        cache.capture_visible(snap, cfg.thumb_max_size);
    }

    double w = snap.focused_output_rect.w > 0 ? snap.focused_output_rect.w : 1920.0;
    double h = snap.focused_output_rect.h > 0 ? snap.focused_output_rect.h : 1200.0;

    GdkScreen* screen = gdk_screen_get_default();
    double res = screen ? gdk_screen_get_resolution(screen) : -1.0;
    double dpi = (res > 40.0) ? res : 96.0;

    i3tv::ViewMode mode =
        (cfg.default_mode == "grid") ? i3tv::ViewMode::Grid : i3tv::ViewMode::Topology;
    i3tv::LayoutResult layout = i3tv::compute_layout(snap, mode, w, h, dpi);

    i3tv::RenderState state;
    for (const auto* tb : layout.all_tiles) {
        if (tb->win.focused) {
            state.selected_con_id = tb->win.con_id;
            break;
        }
    }

    cairo_surface_t* surf = cairo_image_surface_create(
        CAIRO_FORMAT_ARGB32, static_cast<int>(w), static_cast<int>(h));
    cairo_t* cr = cairo_create(surf);
    i3tv::render_overview(cr, cfg, snap, layout, state, cache);
    cairo_destroy(cr);

    cairo_status_t st = cairo_surface_write_to_png(surf, out_path.c_str());
    cairo_surface_destroy(surf);
    if (st != CAIRO_STATUS_SUCCESS) {
        std::fprintf(stderr, "dump-png FAILED: %s\n", cairo_status_to_string(st));
        return 1;
    }
    std::printf("Wrote overview preview (%dx%d @ %.0fdpi) to %s\n",
                static_cast<int>(w), static_cast<int>(h), dpi, out_path.c_str());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    enum class Action {
        Toggle,
        Daemon,
        Show,
        Hide,
        Status,
        Quit,
        SelfTest,
        DumpPng,
    };

    Action action = Action::Toggle;
    std::string config_path;
    std::string dump_path;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "-v" || arg == "--version") {
            std::printf("i3tileview 0.1.0\n");
            return 0;
        } else if (arg == "-d" || arg == "--daemon") {
            action = Action::Daemon;
        } else if (arg == "-t" || arg == "--toggle") {
            action = Action::Toggle;
        } else if (arg == "--show") {
            action = Action::Show;
        } else if (arg == "--hide") {
            action = Action::Hide;
        } else if (arg == "--status") {
            action = Action::Status;
        } else if (arg == "--quit") {
            action = Action::Quit;
        } else if (arg == "--self-test") {
            action = Action::SelfTest;
        } else if (arg == "--config" && i + 1 < argc) {
            config_path = argv[++i];
        } else if (arg == "--dump-png" && i + 1 < argc) {
            action = Action::DumpPng;
            dump_path = argv[++i];
        } else {
            std::fprintf(stderr, "Unknown argument: %s\n", arg.c_str());
            print_usage(argv[0]);
            return 2;
        }
    }

    i3tv::Config cfg = i3tv::load_config(config_path);

    // Control commands to running daemon
    if (action == Action::Toggle || action == Action::Show ||
        action == Action::Hide || action == Action::Status ||
        action == Action::Quit) {
        const char* cmd = "toggle";
        if (action == Action::Show) cmd = "show";
        else if (action == Action::Hide) cmd = "hide";
        else if (action == Action::Status) cmd = "status";
        else if (action == Action::Quit) cmd = "quit";

        std::string reply;
        if (i3tv::send_ctl_command(cmd, reply)) {
            if (action == Action::Status) {
                std::printf("%s\n", reply.c_str());
            }
            return 0;
        }
        if (action != Action::Toggle && action != Action::Show) {
            std::fprintf(stderr, "i3tileview daemon is not running\n");
            return 1;
        }
        // Fallback: no daemon running -> single-shot standalone overlay
    }

    gtk_init(&argc, &argv);

    if (action == Action::SelfTest) {
        return run_self_test(cfg);
    }
    if (action == Action::DumpPng) {
        return run_dump_png(cfg, dump_path);
    }

    bool is_daemon = (action == Action::Daemon);
    i3tv::OverviewApp app(cfg, is_daemon);
    if (!app.init()) {
        return 1;
    }

    i3tv::CtlServer server;
    if (is_daemon) {
        if (!server.start([&](const std::string& cmd) -> std::string {
                if (cmd == "toggle") {
                    app.toggle();
                    return app.is_visible() ? "shown" : "hidden";
                } else if (cmd == "show") {
                    app.show();
                    return "shown";
                } else if (cmd == "hide") {
                    app.hide();
                    return "hidden";
                } else if (cmd == "status") {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "running visible=%s cached_thumbnails=%zu",
                                  app.is_visible() ? "true" : "false",
                                  app.cached_thumbnails());
                    return buf;
                } else if (cmd == "quit") {
                    app.hide();
                    if (g_main_loop) g_main_loop_quit(g_main_loop);
                    return "quitting";
                }
                return "unknown";
            })) {
            std::fprintf(stderr, "i3tileview: daemon already running (lock held)\n");
            return 1;
        }
    } else {
        app.set_on_hide_callback([&]() {
            if (g_main_loop) g_main_loop_quit(g_main_loop);
        });
        app.show();
    }

    g_main_loop = g_main_loop_new(nullptr, FALSE);
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    g_main_loop_run(g_main_loop);

    server.stop();
    app.shutdown();
    g_main_loop_unref(g_main_loop);
    g_main_loop = nullptr;
    return 0;
}
