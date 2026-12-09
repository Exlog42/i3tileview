#include "capture.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include <cairo/cairo-xlib.h>
#include <gdk/gdk.h>
#include <gtk/gtk.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>

namespace i3tv {
namespace {

int g_x11_error_code = 0;

int guarded_x11_error_handler(Display* /*dpy*/, XErrorEvent* ev) {
    g_x11_error_code = ev ? ev->error_code : 1;
    return 0;
}

class X11ErrorGuard {
public:
    explicit X11ErrorGuard(Display* dpy) : dpy_(dpy) {
        g_x11_error_code = 0;
        prev_ = XSetErrorHandler(guarded_x11_error_handler);
    }
    ~X11ErrorGuard() {
        if (dpy_) {
            XSync(dpy_, False);
        }
        XSetErrorHandler(prev_);
    }
    int error() const { return g_x11_error_code; }
    void reset(Display* dpy) {
        if (dpy) XSync(dpy, False);
        g_x11_error_code = 0;
    }

private:
    Display* dpy_;
    XErrorHandler prev_;
};

void compute_scaled_size(int src_w, int src_h, int max_dim, int& dst_w, int& dst_h) {
    if (src_w <= 0 || src_h <= 0) {
        dst_w = 1;
        dst_h = 1;
        return;
    }
    if (src_w <= max_dim && src_h <= max_dim) {
        dst_w = src_w;
        dst_h = src_h;
        return;
    }
    if (src_w >= src_h) {
        dst_w = max_dim;
        dst_h = std::max(1, static_cast<int>(
                                static_cast<double>(src_h) * max_dim / src_w + 0.5));
    } else {
        dst_h = max_dim;
        dst_w = std::max(1, static_cast<int>(
                                static_cast<double>(src_w) * max_dim / src_h + 0.5));
    }
}

std::string to_lower_str(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

Window find_toplevel_frame(Display* dpy, Window client) {
    Window root_return = None;
    Window parent_return = None;
    Window* children = nullptr;
    unsigned int nchildren = 0;
    Window current = client;
    Window root = DefaultRootWindow(dpy);

    for (int depth = 0; depth < 8; ++depth) {
        if (!XQueryTree(dpy, current, &root_return, &parent_return, &children, &nchildren)) {
            break;
        }
        if (children) {
            XFree(children);
            children = nullptr;
        }
        if (parent_return == None || parent_return == root || parent_return == root_return) {
            return current;
        }
        current = parent_return;
    }
    return client;
}

}  // namespace

WindowCaptureCache::~WindowCaptureCache() {
    shutdown();
}

bool WindowCaptureCache::init() {
    if (cache_dir_.empty()) {
        const char* xdg = std::getenv("XDG_RUNTIME_DIR");
        if (xdg && *xdg) {
            cache_dir_ = std::string(xdg) + "/i3tileview-thumbs";
        } else {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "/tmp/i3tileview-thumbs-%u",
                          static_cast<unsigned>(::getuid()));
            cache_dir_ = buf;
        }
        ::mkdir(cache_dir_.c_str(), 0700);
    }

    if (dpy_) return true;
    dpy_ = XOpenDisplay(nullptr);
    if (!dpy_) return false;

    int event_base = 0;
    int error_base = 0;
    has_composite_ = XCompositeQueryExtension(dpy_, &event_base, &error_base) != False;
    if (has_composite_) {
        int major = 0, minor = 4;
        XCompositeQueryVersion(dpy_, &major, &minor);
        if (major == 0 && minor < 2) {
            has_composite_ = false;
        }
    }
    return true;
}

std::string WindowCaptureCache::thumb_path(uint32_t xid) const {
    if (cache_dir_.empty() || xid == 0) return "";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "/%u.png", xid);
    return cache_dir_ + buf;
}

void WindowCaptureCache::save_thumb_disk(uint32_t xid, cairo_surface_t* surf) const {
    std::string final_path = thumb_path(xid);
    if (final_path.empty() || !surf) return;
    std::string tmp_path = final_path + ".tmp";
    if (cairo_surface_write_to_png(surf, tmp_path.c_str()) == CAIRO_STATUS_SUCCESS) {
        if (::rename(tmp_path.c_str(), final_path.c_str()) != 0) {
            ::unlink(tmp_path.c_str());
        }
    } else {
        ::unlink(tmp_path.c_str());
    }
}

WindowCaptureCache::SurfacePtr WindowCaptureCache::load_thumb_disk(uint32_t xid) const {
    std::string path = thumb_path(xid);
    if (path.empty() || ::access(path.c_str(), R_OK) != 0) return nullptr;
    SurfacePtr s(cairo_image_surface_create_from_png(path.c_str()));
    if (!s || cairo_surface_status(s.get()) != CAIRO_STATUS_SUCCESS) {
        return nullptr;
    }
    if (cairo_image_surface_get_width(s.get()) <= 0 ||
        cairo_image_surface_get_height(s.get()) <= 0) {
        return nullptr;
    }
    return s;
}

void WindowCaptureCache::load_cached_for_snapshot(const DesktopSnapshot& snap) {
    auto try_load = [&](uint32_t xid) {
        if (xid == 0 || thumbnails_.count(xid)) return;
        if (SurfacePtr s = load_thumb_disk(xid)) {
            thumbnails_[xid] = std::move(s);
        }
    };
    for (const auto& ws : snap.workspaces) {
        for (const auto& w : ws.tiled_windows) try_load(w.xid);
        for (const auto& w : ws.floating_windows) try_load(w.xid);
    }
    for (const auto& w : snap.scratchpad_windows) try_load(w.xid);
}

void WindowCaptureCache::shutdown() {
    thumbnails_.clear();
    xid_icons_.clear();
    class_icons_.clear();
    if (dpy_) {
        XCloseDisplay(dpy_);
        dpy_ = nullptr;
    }
    has_composite_ = false;
}

WindowCaptureCache::SurfacePtr WindowCaptureCache::try_xcomposite_capture(uint32_t xid,
                                                                          int max_dim) {
    if (!dpy_ || !has_composite_ || xid == 0) return nullptr;

    X11ErrorGuard guard(dpy_);

    XWindowAttributes client_attr{};
    if (!XGetWindowAttributes(dpy_, static_cast<Window>(xid), &client_attr)) {
        return nullptr;
    }
    XSync(dpy_, False);
    if (guard.error() != 0) return nullptr;
    if (client_attr.map_state != IsViewable || client_attr.c_class == InputOnly ||
        client_attr.width <= 0 || client_attr.height <= 0) {
        return nullptr;
    }

    int client_w = client_attr.width;
    int client_h = client_attr.height;
    int crop_x = 0;
    int crop_y = 0;
    int pix_w = client_w;
    int pix_h = client_h;
    Visual* visual = client_attr.visual;

    Pixmap pixmap = XCompositeNameWindowPixmap(dpy_, static_cast<Window>(xid));
    XSync(dpy_, False);

    if (guard.error() != 0 || pixmap == None) {
        if (pixmap != None) {
            XFreePixmap(dpy_, pixmap);
            pixmap = None;
        }
        guard.reset(dpy_);

        // Fallback for i3 reparenting frames: name the top-level frame window
        // and crop to the client window region via XTranslateCoordinates.
        Window frame = find_toplevel_frame(dpy_, static_cast<Window>(xid));
        if (frame == None || frame == static_cast<Window>(xid)) {
            return nullptr;
        }
        XWindowAttributes frame_attr{};
        if (!XGetWindowAttributes(dpy_, frame, &frame_attr)) {
            return nullptr;
        }
        XSync(dpy_, False);
        if (guard.error() != 0 || frame_attr.map_state != IsViewable ||
            frame_attr.width <= 0 || frame_attr.height <= 0) {
            return nullptr;
        }
        int dx = 0, dy = 0;
        Window child = None;
        if (XTranslateCoordinates(dpy_, static_cast<Window>(xid), frame, 0, 0,
                                  &dx, &dy, &child)) {
            crop_x = std::max(0, dx);
            crop_y = std::max(0, dy);
        }
        pixmap = XCompositeNameWindowPixmap(dpy_, frame);
        XSync(dpy_, False);
        if (guard.error() != 0 || pixmap == None) {
            if (pixmap != None) XFreePixmap(dpy_, pixmap);
            return nullptr;
        }
        pix_w = frame_attr.width;
        pix_h = frame_attr.height;
        visual = frame_attr.visual;
    }

    if (!visual) {
        XFreePixmap(dpy_, pixmap);
        return nullptr;
    }

    cairo_surface_t* xsurf = cairo_xlib_surface_create(dpy_, pixmap, visual, pix_w, pix_h);
    if (!xsurf || cairo_surface_status(xsurf) != CAIRO_STATUS_SUCCESS) {
        if (xsurf) cairo_surface_destroy(xsurf);
        XFreePixmap(dpy_, pixmap);
        return nullptr;
    }

    int dst_w = 1, dst_h = 1;
    compute_scaled_size(client_w, client_h, max_dim, dst_w, dst_h);

    SurfacePtr img(cairo_image_surface_create(CAIRO_FORMAT_RGB24, dst_w, dst_h));
    if (!img || cairo_surface_status(img.get()) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(xsurf);
        XFreePixmap(dpy_, pixmap);
        return nullptr;
    }

    cairo_t* cr = cairo_create(img.get());
    // Fill opaque background first so ARGB transparent terminals look crisp
    cairo_set_source_rgb(cr, 0x16 / 255.0, 0x18 / 255.0, 0x1C / 255.0);
    cairo_paint(cr);

    double sx = static_cast<double>(dst_w) / static_cast<double>(client_w);
    double sy = static_cast<double>(dst_h) / static_cast<double>(client_h);
    cairo_scale(cr, sx, sy);
    cairo_set_source_surface(cr, xsurf, -static_cast<double>(crop_x),
                             -static_cast<double>(crop_y));
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_destroy(cr);

    cairo_surface_destroy(xsurf);
    XFreePixmap(dpy_, pixmap);
    XSync(dpy_, False);
    return img;
}

WindowCaptureCache::SurfacePtr WindowCaptureCache::try_xgetimage_capture(uint32_t xid,
                                                                         int max_dim) {
    if (!dpy_ || xid == 0) return nullptr;
    X11ErrorGuard guard(dpy_);

    XWindowAttributes attr{};
    if (!XGetWindowAttributes(dpy_, static_cast<Window>(xid), &attr)) {
        return nullptr;
    }
    XSync(dpy_, False);
    if (guard.error() != 0 || attr.map_state != IsViewable ||
        attr.c_class == InputOnly || attr.width <= 0 || attr.height <= 0) {
        return nullptr;
    }

    XImage* ximg = XGetImage(dpy_, static_cast<Window>(xid), 0, 0,
                             static_cast<unsigned int>(attr.width),
                             static_cast<unsigned int>(attr.height),
                             AllPlanes, ZPixmap);
    XSync(dpy_, False);
    if (guard.error() != 0 || !ximg) {
        if (ximg) XDestroyImage(ximg);
        return nullptr;
    }

    SurfacePtr full(cairo_image_surface_create(CAIRO_FORMAT_RGB24, attr.width, attr.height));
    if (!full || cairo_surface_status(full.get()) != CAIRO_STATUS_SUCCESS) {
        XDestroyImage(ximg);
        return nullptr;
    }

    cairo_surface_flush(full.get());
    uint8_t* data = cairo_image_surface_get_data(full.get());
    int stride = cairo_image_surface_get_stride(full.get());
    for (int y = 0; y < attr.height; ++y) {
        uint32_t* row = reinterpret_cast<uint32_t*>(data + y * stride);
        for (int x = 0; x < attr.width; ++x) {
            unsigned long px = XGetPixel(ximg, x, y);
            uint8_t r = static_cast<uint8_t>((px & ximg->red_mask) >> 16);
            uint8_t g = static_cast<uint8_t>((px & ximg->green_mask) >> 8);
            uint8_t b = static_cast<uint8_t>(px & ximg->blue_mask);
            row[x] = (0xFFu << 24) | (static_cast<uint32_t>(r) << 16) |
                     (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
        }
    }
    cairo_surface_mark_dirty(full.get());
    XDestroyImage(ximg);

    int dst_w = 1, dst_h = 1;
    compute_scaled_size(attr.width, attr.height, max_dim, dst_w, dst_h);
    if (dst_w == attr.width && dst_h == attr.height) {
        return full;
    }

    SurfacePtr scaled(cairo_image_surface_create(CAIRO_FORMAT_RGB24, dst_w, dst_h));
    cairo_t* cr = cairo_create(scaled.get());
    cairo_scale(cr, static_cast<double>(dst_w) / attr.width,
                static_cast<double>(dst_h) / attr.height);
    cairo_set_source_surface(cr, full.get(), 0.0, 0.0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_destroy(cr);
    return scaled;
}

bool WindowCaptureCache::capture_window(uint32_t xid, int max_dim) {
    if (!dpy_ && !init()) return false;
    if (xid == 0) return false;

    SurfacePtr surf = try_xcomposite_capture(xid, max_dim);
    // Only fall back to XGetImage when XComposite is unavailable; otherwise XGetImage
    // would grab pixels from windows stacked on top of the target window.
    if (!surf && !has_composite_) {
        surf = try_xgetimage_capture(xid, max_dim);
    }
    if (!surf) {
        // Keep previously cached thumbnail if window is simply unmapped or unavailable
        return false;
    }
    save_thumb_disk(xid, surf.get());
    thumbnails_[xid] = std::move(surf);
    return true;
}

CaptureStats WindowCaptureCache::capture_visible(const DesktopSnapshot& snap, int max_dim) {
    CaptureStats stats;
    auto t0 = std::chrono::steady_clock::now();

    if (cache_dir_.empty()) {
        init();
    }
    load_cached_for_snapshot(snap);

    std::unordered_set<uint32_t> live_xids;
    for (const auto& ws : snap.workspaces) {
        for (const auto& w : ws.tiled_windows) {
            if (w.xid != 0) live_xids.insert(w.xid);
            if (w.actually_visible) {
                if (capture_window(w.xid, max_dim)) ++stats.captured;
                else ++stats.skipped;
            }
        }
        for (const auto& w : ws.floating_windows) {
            if (w.xid != 0) live_xids.insert(w.xid);
            if (w.actually_visible) {
                if (capture_window(w.xid, max_dim)) ++stats.captured;
                else ++stats.skipped;
            }
        }
    }
    for (const auto& w : snap.scratchpad_windows) {
        if (w.xid != 0) live_xids.insert(w.xid);
    }

    prune(live_xids);
    auto t1 = std::chrono::steady_clock::now();
    stats.elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return stats;
}

cairo_surface_t* WindowCaptureCache::get_thumbnail(uint32_t xid) const {
    auto it = thumbnails_.find(xid);
    return it != thumbnails_.end() ? it->second.get() : nullptr;
}

WindowCaptureCache::SurfacePtr WindowCaptureCache::read_net_wm_icon(uint32_t xid) {
    if (!dpy_ || xid == 0) return nullptr;
    X11ErrorGuard guard(dpy_);

    Atom prop = XInternAtom(dpy_, "_NET_WM_ICON", False);
    Atom cardinal = XA_CARDINAL;
    Atom actual_type = None;
    int actual_format = 0;
    unsigned long nitems = 0;
    unsigned long bytes_after = 0;
    unsigned char* raw = nullptr;

    if (XGetWindowProperty(dpy_, static_cast<Window>(xid), prop, 0, 262144, False,
                           cardinal, &actual_type, &actual_format,
                           &nitems, &bytes_after, &raw) != Success ||
        !raw) {
        return nullptr;
    }
    XSync(dpy_, False);
    if (guard.error() != 0 || actual_format != 32 || nitems < 3) {
        XFree(raw);
        return nullptr;
    }

    // Xlib returns format 32 as unsigned long array (64-bit on LP64)
    const unsigned long* data = reinterpret_cast<const unsigned long*>(raw);
    size_t best_idx = 0;
    unsigned long best_w = 0, best_h = 0;
    int best_score = 1000000;

    size_t idx = 0;
    while (idx + 2 <= nitems) {
        unsigned long w = data[idx];
        unsigned long h = data[idx + 1];
        if (w == 0 || h == 0 || w > 512 || h > 512) break;
        size_t px_count = static_cast<size_t>(w) * static_cast<size_t>(h);
        if (idx + 2 + px_count > nitems) break;

        int target = 40;
        int score = std::abs(static_cast<int>(w) - target);
        if (best_w == 0 || score < best_score) {
            best_score = score;
            best_w = w;
            best_h = h;
            best_idx = idx + 2;
        }
        idx += 2 + px_count;
    }

    if (best_w == 0 || best_h == 0) {
        XFree(raw);
        return nullptr;
    }

    int iw = static_cast<int>(best_w);
    int ih = static_cast<int>(best_h);
    SurfacePtr surf(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, iw, ih));
    if (!surf || cairo_surface_status(surf.get()) != CAIRO_STATUS_SUCCESS) {
        XFree(raw);
        return nullptr;
    }

    cairo_surface_flush(surf.get());
    uint8_t* dst = cairo_image_surface_get_data(surf.get());
    int stride = cairo_image_surface_get_stride(surf.get());

    for (int y = 0; y < ih; ++y) {
        uint32_t* row = reinterpret_cast<uint32_t*>(dst + y * stride);
        for (int x = 0; x < iw; ++x) {
            uint32_t argb = static_cast<uint32_t>(data[best_idx + y * iw + x]);
            uint8_t a = static_cast<uint8_t>((argb >> 24) & 0xFF);
            uint8_t r = static_cast<uint8_t>((argb >> 16) & 0xFF);
            uint8_t g = static_cast<uint8_t>((argb >> 8) & 0xFF);
            uint8_t b = static_cast<uint8_t>(argb & 0xFF);
            // Cairo ARGB32 expects premultiplied alpha
            if (a < 255) {
                r = static_cast<uint8_t>((r * a + 127) / 255);
                g = static_cast<uint8_t>((g * a + 127) / 255);
                b = static_cast<uint8_t>((b * a + 127) / 255);
            }
            row[x] = (static_cast<uint32_t>(a) << 24) |
                     (static_cast<uint32_t>(r) << 16) |
                     (static_cast<uint32_t>(g) << 8) |
                     static_cast<uint32_t>(b);
        }
    }
    cairo_surface_mark_dirty(surf.get());
    XFree(raw);
    return surf;
}

WindowCaptureCache::SurfacePtr WindowCaptureCache::lookup_theme_icon(
    const std::string& wm_class,
    const std::string& wm_instance) {
    GtkIconTheme* theme = gtk_icon_theme_get_default();
    if (!theme) return nullptr;

    std::vector<std::string> candidates;
    if (!wm_instance.empty()) candidates.push_back(to_lower_str(wm_instance));
    if (!wm_class.empty()) candidates.push_back(to_lower_str(wm_class));
    if (!wm_class.empty()) candidates.push_back(wm_class);

    // Common desktop icon name aliases
    std::string cls_low = to_lower_str(wm_class);
    if (cls_low == "code" || cls_low == "code-oss") {
        candidates.push_back("visual-studio-code");
        candidates.push_back("vscode");
    } else if (cls_low == "google-chrome") {
        candidates.push_back("google-chrome");
    } else if (cls_low == "telegramdesktop") {
        candidates.push_back("telegram");
    }

    for (const auto& name : candidates) {
        if (name.empty()) continue;
        GError* err = nullptr;
        GdkPixbuf* pb = gtk_icon_theme_load_icon(theme, name.c_str(), 48,
                                                 GTK_ICON_LOOKUP_FORCE_SIZE, &err);
        if (err) g_error_free(err);
        if (pb) {
            cairo_surface_t* s = gdk_cairo_surface_create_from_pixbuf(pb, 1, nullptr);
            g_object_unref(pb);
            if (s && cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) {
                return SurfacePtr(s);
            }
            if (s) cairo_surface_destroy(s);
        }
    }
    return nullptr;
}

cairo_surface_t* WindowCaptureCache::get_icon(uint32_t xid,
                                              const std::string& wm_class,
                                              const std::string& wm_instance) {
    if (xid != 0) {
        auto it = xid_icons_.find(xid);
        if (it != xid_icons_.end()) return it->second.get();

        if (SurfacePtr s = read_net_wm_icon(xid)) {
            cairo_surface_t* raw = s.get();
            xid_icons_[xid] = std::move(s);
            return raw;
        }
    }

    std::string key = to_lower_str(wm_class) + "|" + to_lower_str(wm_instance);
    if (key != "|") {
        auto it = class_icons_.find(key);
        if (it != class_icons_.end()) return it->second.get();

        if (SurfacePtr s = lookup_theme_icon(wm_class, wm_instance)) {
            cairo_surface_t* raw = s.get();
            class_icons_[key] = std::move(s);
            return raw;
        }
    }

    return nullptr;
}

void WindowCaptureCache::evict(uint32_t xid) {
    thumbnails_.erase(xid);
    xid_icons_.erase(xid);
    std::string p = thumb_path(xid);
    if (!p.empty()) ::unlink(p.c_str());
}

void WindowCaptureCache::prune(const std::unordered_set<uint32_t>& live_xids) {
    for (auto it = thumbnails_.begin(); it != thumbnails_.end();) {
        if (live_xids.count(it->first) == 0) {
            std::string p = thumb_path(it->first);
            if (!p.empty()) ::unlink(p.c_str());
            it = thumbnails_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = xid_icons_.begin(); it != xid_icons_.end();) {
        if (live_xids.count(it->first) == 0) it = xid_icons_.erase(it);
        else ++it;
    }
}

}  // namespace i3tv
