#pragma once

#include "model.hpp"

#include <cairo/cairo.h>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

// Forward declare X11 Display to avoid leaking X11 macros into callers
struct _XDisplay;
using Display = struct _XDisplay;

namespace i3tv {

struct CaptureStats {
    int captured = 0;
    int skipped = 0;
    double elapsed_ms = 0.0;
};

class WindowCaptureCache {
public:
    WindowCaptureCache() = default;
    ~WindowCaptureCache();

    WindowCaptureCache(const WindowCaptureCache&) = delete;
    WindowCaptureCache& operator=(const WindowCaptureCache&) = delete;

    bool init();
    void shutdown();

    bool has_composite() const { return has_composite_; }

    bool capture_window(uint32_t xid, int max_dim);
    CaptureStats capture_visible(const DesktopSnapshot& snap, int max_dim);
    void load_cached_for_snapshot(const DesktopSnapshot& snap);

    cairo_surface_t* get_thumbnail(uint32_t xid) const;
    cairo_surface_t* get_icon(uint32_t xid,
                              const std::string& wm_class,
                              const std::string& wm_instance);

    void evict(uint32_t xid);
    void prune(const std::unordered_set<uint32_t>& live_xids);
    size_t cached_count() const { return thumbnails_.size(); }

private:
    struct SurfaceDeleter {
        void operator()(cairo_surface_t* s) const {
            if (s) cairo_surface_destroy(s);
        }
    };
    using SurfacePtr = std::unique_ptr<cairo_surface_t, SurfaceDeleter>;

    Display* dpy_ = nullptr;
    bool has_composite_ = false;
    std::string cache_dir_;
    std::unordered_map<uint32_t, SurfacePtr> thumbnails_;
    std::unordered_map<uint32_t, SurfacePtr> xid_icons_;
    std::unordered_map<std::string, SurfacePtr> class_icons_;

    std::string thumb_path(uint32_t xid) const;
    void save_thumb_disk(uint32_t xid, cairo_surface_t* surf) const;
    SurfacePtr load_thumb_disk(uint32_t xid) const;
    SurfacePtr try_xcomposite_capture(uint32_t xid, int max_dim);
    SurfacePtr try_xgetimage_capture(uint32_t xid, int max_dim);
    SurfacePtr read_net_wm_icon(uint32_t xid);
    SurfacePtr lookup_theme_icon(const std::string& wm_class, const std::string& wm_instance);
};

}  // namespace i3tv
