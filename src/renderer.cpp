#include "renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <pango/pangocairo.h>

namespace i3tv {
namespace {

void set_color(cairo_t* cr, const Color& c, double alpha_mul = 1.0) {
    cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a * alpha_mul);
}

void path_rounded_rect(cairo_t* cr, double x, double y, double w, double h, double radius) {
    double r = std::clamp(radius, 0.0, std::min(w, h) * 0.5);
    if (r <= 0.1) {
        cairo_rectangle(cr, x, y, w, h);
        return;
    }
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -90.0 * kDeg, 0.0 * kDeg);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0 * kDeg, 90.0 * kDeg);
    cairo_arc(cr, x + r, y + h - r, r, 90.0 * kDeg, 180.0 * kDeg);
    cairo_arc(cr, x + r, y + r, r, 180.0 * kDeg, 270.0 * kDeg);
    cairo_close_path(cr);
}

void stroke_crisp_rect(cairo_t* cr, double x, double y, double w, double h, double radius, double lw) {
    double snap = (std::abs(lw - 1.0) < 0.25) ? 0.5 : 0.0;
    double rx = std::floor(x) + snap;
    double ry = std::floor(y) + snap;
    double rw = std::max(1.0, std::floor(w) - (snap > 0.0 ? 1.0 : 0.0));
    double rh = std::max(1.0, std::floor(h) - (snap > 0.0 ? 1.0 : 0.0));
    cairo_set_line_width(cr, lw);
    path_rounded_rect(cr, rx, ry, rw, rh, radius);
    cairo_stroke(cr);
}

void draw_dashed_rounded_rect(cairo_t* cr,
                              double x,
                              double y,
                              double w,
                              double h,
                              double radius,
                              double dash_len,
                              double gap_len,
                              double lw) {
    cairo_save(cr);
    double dashes[2] = {dash_len, gap_len};
    cairo_set_dash(cr, dashes, 2, 0.0);
    stroke_crisp_rect(cr, x, y, w, h, radius, lw);
    cairo_restore(cr);
}

void draw_search_icon(cairo_t* cr, double cx, double cy, double r, double lw, const Color& col) {
    cairo_save(cr);
    set_color(cr, col);
    cairo_set_line_width(cr, lw);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_new_sub_path(cr);
    cairo_arc(cr, cx - r * 0.15, cy - r * 0.15, r * 0.68, 0.0, 2.0 * 3.14159265358979323846);
    cairo_move_to(cr, cx + r * 0.35, cy + r * 0.35);
    cairo_line_to(cr, cx + r * 0.95, cy + r * 0.95);
    cairo_stroke(cr);
    cairo_restore(cr);
}

void draw_ws_grid_icon(cairo_t* cr, double x, double y, double sz, const Color& col) {
    cairo_save(cr);
    set_color(cr, col);
    double cell = (sz - 2.0) * 0.5;
    double step = cell + 2.0;
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 2; ++c) {
            path_rounded_rect(cr, x + c * step, y + r * step, cell, cell, 1.0);
            cairo_fill(cr);
        }
    }
    cairo_restore(cr);
}

void draw_window_icon(cairo_t* cr, double x, double y, double sz, double lw, const Color& col) {
    cairo_save(cr);
    set_color(cr, col);
    stroke_crisp_rect(cr, x, y, sz, sz, 1.5, lw);
    cairo_set_line_width(cr, lw);
    double bar_y = std::floor(y + sz * 0.34) + 0.5;
    cairo_move_to(cr, x + 1.0, bar_y);
    cairo_line_to(cr, x + sz - 1.0, bar_y);
    cairo_stroke(cr);
    cairo_restore(cr);
}

void draw_tray_icon(cairo_t* cr, double cx, double cy, double sz, double lw, const Color& col) {
    cairo_save(cr);
    set_color(cr, col);
    cairo_set_line_width(cr, lw);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    double half = sz * 0.5;
    // Tray U-cup
    cairo_move_to(cr, cx - half, cy + half * 0.15);
    cairo_line_to(cr, cx - half, cy + half * 0.85);
    cairo_line_to(cr, cx + half, cy + half * 0.85);
    cairo_line_to(cr, cx + half, cy + half * 0.15);
    // Downward arrow into tray
    cairo_move_to(cr, cx, cy - half * 0.85);
    cairo_line_to(cr, cx, cy + half * 0.35);
    cairo_move_to(cr, cx - half * 0.42, cy - half * 0.05);
    cairo_line_to(cr, cx, cy + half * 0.38);
    cairo_line_to(cr, cx + half * 0.42, cy - half * 0.05);
    cairo_stroke(cr);
    cairo_restore(cr);
}

void draw_plus_glyph(cairo_t* cr, double cx, double cy, double arm, double lw, const Color& col) {
    cairo_save(cr);
    set_color(cr, col);
    cairo_set_line_width(cr, lw);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, cx - arm, cy);
    cairo_line_to(cr, cx + arm, cy);
    cairo_move_to(cr, cx, cy - arm);
    cairo_line_to(cr, cx, cy + arm);
    cairo_stroke(cr);
    cairo_restore(cr);
}

enum class AlignH { Left, Center, Right };

void draw_text(cairo_t* cr,
               const std::string& text,
               const std::string& font_family,
               double px_size,
               bool bold,
               const Color& color,
               double x,
               double y,
               double max_w,
               double box_h,
               AlignH align = AlignH::Left,
               double alpha_mul = 1.0) {
    if (text.empty() || max_w <= 2.0) return;

    PangoLayout* layout = pango_cairo_create_layout(cr);
    pango_layout_set_text(layout, text.c_str(), static_cast<int>(text.size()));

    PangoFontDescription* desc = pango_font_description_new();
    pango_font_description_set_family(desc, font_family.c_str());
    pango_font_description_set_absolute_size(desc, px_size * PANGO_SCALE);
    if (bold) {
        pango_font_description_set_weight(desc, PANGO_WEIGHT_SEMIBOLD);
    }
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);

    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_single_paragraph_mode(layout, TRUE);
    pango_layout_set_width(layout, static_cast<int>(max_w * PANGO_SCALE));
    if (align == AlignH::Center) {
        pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
    } else if (align == AlignH::Right) {
        pango_layout_set_alignment(layout, PANGO_ALIGN_RIGHT);
    } else {
        pango_layout_set_alignment(layout, PANGO_ALIGN_LEFT);
    }

    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    double draw_y = y + (box_h - static_cast<double>(th)) * 0.5;

    set_color(cr, color, alpha_mul);
    cairo_move_to(cr, x, draw_y);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

std::string build_window_tags(const WindowInfo& w) {
    std::string tags;
    auto add = [&](const char* t) {
        if (!tags.empty()) tags += " ";
        tags += t;
    };
    if (w.fullscreen) add("FS");
    if (w.floating && !w.in_scratchpad) add("FLT");
    if (w.sticky) add("PIN");
    if (w.container_kind == ContainerKind::Tabbed) {
        if (w.group_size > 1) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "TAB %d/%d", w.group_index + 1, w.group_size);
            add(buf);
        } else {
            add("TAB");
        }
    } else if (w.container_kind == ContainerKind::Stacked) {
        if (w.group_size > 1) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "STK %d/%d", w.group_index + 1, w.group_size);
            add(buf);
        } else {
            add("STK");
        }
    }
    return tags;
}

void draw_close_button(cairo_t* cr,
                       const Config& cfg,
                       const Rect& cb,
                       double s,
                       bool hot,
                       double alpha = 1.0) {
    if (cb.w <= 1.0 || cb.h <= 1.0) return;
    set_color(cr, hot ? cfg.accent_danger : Color{0.10, 0.11, 0.14, 0.88}, alpha);
    path_rounded_rect(cr, cb.x, cb.y, cb.w, cb.h, std::min(cfg.corner_radius, 2.0));
    cairo_fill(cr);

    set_color(cr, hot ? cfg.accent_danger : cfg.border, alpha);
    stroke_crisp_rect(cr, cb.x, cb.y, cb.w, cb.h, std::min(cfg.corner_radius, 2.0), 1.0);

    set_color(cr, cfg.text_primary, alpha);
    cairo_set_line_width(cr, std::max(1.2, 1.3 * s));
    double m = cb.w * 0.30;
    cairo_move_to(cr, cb.x + m, cb.y + m);
    cairo_line_to(cr, cb.x + cb.w - m, cb.y + cb.h - m);
    cairo_move_to(cr, cb.x + cb.w - m, cb.y + m);
    cairo_line_to(cr, cb.x + m, cb.y + cb.h - m);
    cairo_stroke(cr);
}

void draw_tile_surface_and_caption(cairo_t* cr,
                                   const Config& cfg,
                                   const WindowInfo& w,
                                   const Rect& r,
                                   double s,
                                   double alpha,
                                   bool show_ws_badge,
                                   WindowCaptureCache& cache) {
    // Tile base background
    set_color(cr, cfg.tile_bg, alpha);
    cairo_rectangle(cr, r.x, r.y, r.w, r.h);
    cairo_fill(cr);

    // Reserve bottom caption bar height when tile is big enough
    bool compact = (r.h < 56.0 * s || r.w < 78.0 * s);
    double bar_h = compact ? std::min(r.h, 22.0 * s) : std::min(26.0 * s, r.h * 0.34);
    double thumb_h = std::max(0.0, r.h - bar_h);

    cairo_surface_t* thumb = cfg.enable_thumbnails ? cache.get_thumbnail(w.xid) : nullptr;
    cairo_surface_t* icon = cache.get_icon(w.xid, w.wm_class, w.wm_instance);

    if (thumb && thumb_h >= 20.0 * s) {
        int tw = cairo_image_surface_get_width(thumb);
        int th = cairo_image_surface_get_height(thumb);
        if (tw > 0 && th > 0) {
            double scale_x = r.w / static_cast<double>(tw);
            double scale_y = thumb_h / static_cast<double>(th);
            double sc = std::min(scale_x, scale_y);
            double dw = tw * sc;
            double dh = th * sc;
            double dx = r.x + (r.w - dw) * 0.5;
            double dy = r.y + (thumb_h - dh) * 0.5;

            cairo_save(cr);
            cairo_rectangle(cr, r.x, r.y, r.w, thumb_h);
            cairo_clip(cr);
            cairo_translate(cr, dx, dy);
            cairo_scale(cr, sc, sc);
            cairo_set_source_surface(cr, thumb, 0.0, 0.0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
            cairo_paint_with_alpha(cr, alpha);
            cairo_restore(cr);
        }
    } else if (!compact && thumb_h >= 24.0 * s) {
        double center_y = r.y + thumb_h * 0.5;
        if (icon) {
            int iw = cairo_image_surface_get_width(icon);
            int ih = cairo_image_surface_get_height(icon);
            double target = std::clamp(std::min(r.w, thumb_h) * 0.32, 18.0 * s, 38.0 * s);
            if (iw > 0 && ih > 0) {
                double sc = target / std::max(iw, ih);
                double ix = r.x + (r.w - iw * sc) * 0.5;
                double iy = center_y - (ih * sc) * 0.5 - (r.h > 85.0 * s ? 8.0 * s : 0.0);
                cairo_save(cr);
                cairo_translate(cr, ix, iy);
                cairo_scale(cr, sc, sc);
                cairo_set_source_surface(cr, icon, 0.0, 0.0);
                cairo_paint_with_alpha(cr, 0.9 * alpha);
                cairo_restore(cr);
            }
        }
        if (r.h > 85.0 * s && !w.wm_class.empty()) {
            draw_text(cr, w.wm_class, cfg.mono_font_family, 10.5 * s, false,
                      cfg.text_muted, r.x + 8.0 * s, center_y + 14.0 * s,
                      r.w - 16.0 * s, 16.0 * s, AlignH::Center, alpha);
        }
    }

    // Bottom caption strip
    double bar_y = r.y + r.h - bar_h;
    Color cap_bg = w.focused ? cfg.card_bg_focused : Color{0.07, 0.08, 0.10, 0.88};
    set_color(cr, cap_bg, alpha);
    cairo_rectangle(cr, r.x, bar_y, r.w, bar_h);
    cairo_fill(cr);

    if (thumb_h >= 12.0 * s) {
        set_color(cr, cfg.border, 0.55 * alpha);
        cairo_set_line_width(cr, 1.0);
        double ly = std::floor(bar_y) + 0.5;
        cairo_move_to(cr, r.x, ly);
        cairo_line_to(cr, r.x + r.w, ly);
        cairo_stroke(cr);
    }

    double cur_x = r.x + 6.0 * s;
    double right_pad = 6.0 * s;

    if (show_ws_badge && !w.workspace_name.empty()) {
        double pill_w = 20.0 * s;
        double pill_h = 15.0 * s;
        double pill_y = bar_y + (bar_h - pill_h) * 0.5;
        set_color(cr, w.focused ? cfg.badge_active_bg : cfg.border, 0.9 * alpha);
        path_rounded_rect(cr, cur_x, pill_y, pill_w, pill_h, std::min(cfg.corner_radius, 2.0));
        cairo_fill(cr);
        draw_text(cr, w.workspace_name, cfg.mono_font_family, 10.0 * s, true,
                  cfg.text_primary, cur_x, pill_y, pill_w, pill_h, AlignH::Center, alpha);
        cur_x += pill_w + 5.0 * s;
    }

    if (icon && r.w > 64.0 * s) {
        int iw = cairo_image_surface_get_width(icon);
        int ih = cairo_image_surface_get_height(icon);
        double target = 13.0 * s;
        if (iw > 0 && ih > 0) {
            double sc = target / std::max(iw, ih);
            double iy = bar_y + (bar_h - ih * sc) * 0.5;
            cairo_save(cr);
            cairo_translate(cr, cur_x, iy);
            cairo_scale(cr, sc, sc);
            cairo_set_source_surface(cr, icon, 0.0, 0.0);
            cairo_paint_with_alpha(cr, alpha);
            cairo_restore(cr);
            cur_x += target + 5.0 * s;
        }
    }

    std::string tags = build_window_tags(w);
    double tags_w = 0.0;
    if (!tags.empty() && r.w > 110.0 * s) {
        tags_w = std::min(68.0 * s, static_cast<double>(tags.size()) * 7.2 * s + 4.0 * s);
        draw_text(cr, tags, cfg.mono_font_family, 9.5 * s, false,
                  cfg.text_muted, r.x + r.w - right_pad - tags_w, bar_y,
                  tags_w, bar_h, AlignH::Right, alpha);
        right_pad += tags_w + 4.0 * s;
    }

    double title_w = r.x + r.w - right_pad - cur_x;
    if (title_w > 12.0) {
        draw_text(cr, w.title, cfg.font_family, 11.0 * s, w.focused,
                  w.focused ? cfg.text_primary : cfg.text_secondary,
                  cur_x, bar_y, title_w, bar_h, AlignH::Left, alpha);
    }
}

void draw_drop_edge_tint(cairo_t* cr, const Config& cfg, const Rect& r, DropEdge edge) {
    if (edge == DropEdge::IntoGroup) {
        set_color(cr, cfg.accent_hover, 0.14);
        cairo_rectangle(cr, r.x, r.y, r.w, r.h);
        cairo_fill(cr);
        return;
    }
    set_color(cr, cfg.accent_hover, 0.24);
    if (edge == DropEdge::Left) {
        cairo_rectangle(cr, r.x, r.y, r.w * 0.45, r.h);
    } else if (edge == DropEdge::Right) {
        cairo_rectangle(cr, r.x + r.w * 0.55, r.y, r.w * 0.45, r.h);
    } else if (edge == DropEdge::Top) {
        cairo_rectangle(cr, r.x, r.y, r.w, r.h * 0.38);
    } else if (edge == DropEdge::Bottom) {
        cairo_rectangle(cr, r.x, r.y + r.h * 0.62, r.w, r.h * 0.38);
    }
    cairo_fill(cr);
}

void draw_plus_icon(cairo_t* cr, const Color& col, double cx, double cy, double arm, double lw) {
    set_color(cr, col);
    cairo_set_line_width(cr, lw);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, cx - arm, cy);
    cairo_line_to(cr, cx + arm, cy);
    cairo_move_to(cr, cx, cy - arm);
    cairo_line_to(cr, cx, cy + arm);
    cairo_stroke(cr);
}

void draw_drop_edge_bar(cairo_t* cr, const Config& cfg, const Rect& r, DropEdge edge, double s) {
    if (edge == DropEdge::IntoGroup) {
        double pw = std::min(r.w * 0.45, 26.0 * s);
        double ph = std::min(r.h * 0.35, 18.0 * s);
        if (pw >= 12.0 && ph >= 12.0) {
            double px = r.x + (r.w - pw) * 0.5;
            double py = r.y + 4.0 * s;
            set_color(cr, cfg.accent_hover, 0.92);
            path_rounded_rect(cr, px, py, pw, ph, ph * 0.35);
            cairo_fill(cr);
            draw_plus_icon(cr, Color{0.05, 0.06, 0.08, 1.0},
                           px + pw * 0.5, py + ph * 0.5, 4.0 * s, std::max(1.6, 1.8 * s));
        }
        return;
    }
    double bw = std::max(3.0, 3.5 * s);
    set_color(cr, cfg.accent_hover);
    if (edge == DropEdge::Left) {
        path_rounded_rect(cr, r.x - bw * 0.5, r.y + 3.0 * s, bw, r.h - 6.0 * s, bw * 0.5);
    } else if (edge == DropEdge::Right) {
        path_rounded_rect(cr, r.x + r.w - bw * 0.5, r.y + 3.0 * s, bw, r.h - 6.0 * s, bw * 0.5);
    } else if (edge == DropEdge::Top) {
        path_rounded_rect(cr, r.x + 3.0 * s, r.y - bw * 0.5, r.w - 6.0 * s, bw, bw * 0.5);
    } else if (edge == DropEdge::Bottom) {
        path_rounded_rect(cr, r.x + 3.0 * s, r.y + r.h - bw * 0.5, r.w - 6.0 * s, bw, bw * 0.5);
    }
    cairo_fill(cr);
}

void draw_tile(cairo_t* cr,
               const Config& cfg,
               const TileBox& tb,
               const LayoutResult& layout,
               const RenderState& state,
               WindowCaptureCache& cache,
               double scroll_offset,
               bool show_ws_badge) {
    double s = layout.ui_scale;
    const WindowInfo& w = tb.win;
    Rect r = tb.rect;
    r.y -= scroll_offset;

    if (r.y + r.h < layout.viewport_rect.y - 4.0 ||
        r.y > layout.viewport_rect.y + layout.viewport_rect.h + 4.0) {
        return;
    }

    bool match = matches_filter(w, state.filter_query);
    double alpha = match ? 1.0 : 0.22;
    if (state.dragging && state.drag_win.con_id == w.con_id) {
        alpha *= 0.35;
    }

    bool is_hovered = (state.hovered_con_id == w.con_id && !state.dragging);
    bool is_selected = (state.selected_con_id == w.con_id);
    bool is_drop_target = (state.dragging && state.drop_kind == DropKind::MoveWorkspace &&
                           !state.drop_reorder_tab &&
                           state.drop_target_con_id == w.con_id &&
                           state.drop_edge != DropEdge::Unset);
    bool is_drop_grid_ws = (layout.mode == ViewMode::Grid && state.dragging &&
                            state.drop_kind == DropKind::MoveWorkspace &&
                            state.drop_ws_name == w.workspace_name && !is_drop_target);

    cairo_save(cr);
    path_rounded_rect(cr, r.x, r.y, r.w, r.h, cfg.corner_radius);
    cairo_clip(cr);

    draw_tile_surface_and_caption(cr, cfg, w, r, s, alpha, show_ws_badge, cache);

    if (is_hovered) {
        Rect cb = tb.close_btn_rect;
        cb.y -= scroll_offset;
        draw_close_button(cr, cfg, cb, s, state.hovered_close, 1.0);
    }

    if (is_drop_target) {
        draw_drop_edge_tint(cr, cfg, r, state.drop_edge);
    } else if (is_drop_grid_ws) {
        set_color(cr, cfg.accent_hover, 0.12);
        cairo_paint(cr);
    }

    cairo_restore(cr);

    // Tile border
    Color border_col = cfg.border;
    double border_lw = 1.0;
    if (is_drop_target || is_drop_grid_ws) {
        border_col = cfg.accent_hover;
        border_lw = 2.0;
    } else if (w.urgent) {
        border_col = cfg.accent_urgent;
        border_lw = 2.0;
    } else if (is_hovered) {
        border_col = cfg.accent_hover;
        border_lw = 1.5;
    } else if (w.focused || is_selected) {
        border_col = cfg.border_focused;
        border_lw = 2.0;
    }
    set_color(cr, border_col, alpha);
    stroke_crisp_rect(cr, r.x, r.y, r.w, r.h, cfg.corner_radius, border_lw);

    if (is_drop_target) {
        draw_drop_edge_bar(cr, cfg, r, state.drop_edge, s);
    }
}

void draw_container_group(cairo_t* cr,
                          const Config& cfg,
                          const ContainerGroupBox& grp,
                          const LayoutResult& layout,
                          const RenderState& state,
                          WindowCaptureCache& cache,
                          double scroll_offset) {
    const TileBox* disp = resolve_group_displayed_tab(grp, state);
    if (!disp) return;

    double s = layout.ui_scale;
    Rect bounds = grp.bounds;
    bounds.y -= scroll_offset;
    if (bounds.y + bounds.h < layout.viewport_rect.y - 4.0 ||
        bounds.y > layout.viewport_rect.y + layout.viewport_rect.h + 4.0) {
        return;
    }

    Rect tab_bar = grp.tab_bar_rect;
    tab_bar.y -= scroll_offset;
    Rect prev = grp.preview_rect;
    prev.y -= scroll_offset;

    const WindowInfo& dw = disp->win;
    bool match_disp = matches_filter(dw, state.filter_query);
    bool any_match = false;
    bool any_focused = false;
    bool any_urgent = false;
    bool any_selected = false;
    for (const auto& tb : grp.tab_tiles) {
        if (matches_filter(tb.win, state.filter_query)) any_match = true;
        if (tb.win.focused) any_focused = true;
        if (tb.win.urgent) any_urgent = true;
        if (tb.win.con_id == state.selected_con_id) any_selected = true;
    }

    double group_alpha = any_match ? 1.0 : 0.22;
    double prev_alpha = match_disp ? 1.0 : 0.22;
    if (state.dragging && state.drag_win.con_id == dw.con_id) {
        prev_alpha *= 0.35;
    }

    bool is_hovered_group = (!state.dragging && state.hovered_group_id == grp.group_id);
    bool is_drop_group = (state.dragging && state.drop_kind == DropKind::MoveWorkspace &&
                          !state.drop_reorder_tab &&
                          state.drop_group_id == grp.group_id &&
                          state.drop_edge != DropEdge::Unset);

    cairo_save(cr);
    path_rounded_rect(cr, bounds.x, bounds.y, bounds.w, bounds.h, cfg.corner_radius);
    cairo_clip(cr);

    // 1. Tab / Stack header bar
    set_color(cr, Color{0.06, 0.07, 0.09, 0.96}, group_alpha);
    cairo_rectangle(cr, tab_bar.x, tab_bar.y, tab_bar.w, tab_bar.h);
    cairo_fill(cr);

    bool stacked = (grp.kind == ContainerKind::Stacked);
    for (size_t i = 0; i < grp.tab_tiles.size(); ++i) {
        const auto& tb = grp.tab_tiles[i];
        Rect tr = tb.rect;
        tr.y -= scroll_offset;

        bool tmatch = matches_filter(tb.win, state.filter_query);
        double ta = tmatch ? 1.0 : 0.25;
        if (state.dragging && state.drag_win.con_id == tb.win.con_id) {
            ta *= 0.35;
        }
        bool is_disp = (tb.win.con_id == dw.con_id);
        bool is_tab_hover = (!state.dragging && state.hovered_tab_con_id == tb.win.con_id);
        bool is_tab_sel = (state.selected_con_id == tb.win.con_id);

        if (is_disp) {
            set_color(cr, tb.win.focused ? cfg.badge_active_bg : cfg.card_bg_focused, ta);
            cairo_rectangle(cr, tr.x, tr.y, tr.w, tr.h);
            cairo_fill(cr);
        } else if (is_tab_hover || is_tab_sel) {
            set_color(cr, Color{0.17, 0.20, 0.25, 0.92}, ta);
            cairo_rectangle(cr, tr.x, tr.y, tr.w, tr.h);
            cairo_fill(cr);
        }

        // Top accent bar on the currently displayed tab (or focused/urgent)
        if (is_disp || tb.win.urgent) {
            Color stripe = tb.win.urgent ? cfg.accent_urgent
                                         : (tb.win.focused ? cfg.border_focused : cfg.accent_hover);
            set_color(cr, stripe, ta);
            if (stacked) {
                cairo_rectangle(cr, tr.x, tr.y, std::max(2.0, 2.5 * s), tr.h);
            } else {
                cairo_rectangle(cr, tr.x, tr.y, tr.w, std::max(2.0, 2.0 * s));
            }
            cairo_fill(cr);
        } else if (tb.win.group_active) {
            // Subtle muted underline on i3's active tab while hover-peeking another tab
            set_color(cr, cfg.border_focused, 0.65 * ta);
            cairo_rectangle(cr, tr.x + 4.0 * s, tr.y + tr.h - 2.0, std::max(4.0, tr.w - 8.0 * s), 1.5);
            cairo_fill(cr);
        }

        // Divider between tabs/rows
        if (i + 1 < grp.tab_tiles.size()) {
            set_color(cr, cfg.border, 0.65 * group_alpha);
            cairo_set_line_width(cr, 1.0);
            if (stacked) {
                double ly = std::floor(tr.y + tr.h) + 0.5;
                cairo_move_to(cr, tr.x, ly);
                cairo_line_to(cr, tr.x + tr.w, ly);
            } else {
                double lx = std::floor(tr.x + tr.w) + 0.5;
                cairo_move_to(cr, lx, tr.y + 2.0 * s);
                cairo_line_to(cr, lx, tr.y + tr.h - 2.0 * s);
            }
            cairo_stroke(cr);
        }

        // App icon + concise title inside tab pill
        double cx = tr.x + 6.0 * s;
        double right_pad = 5.0 * s;
        if (is_tab_hover && tb.close_btn_rect.w > 0.0) {
            right_pad += tb.close_btn_rect.w + 4.0 * s;
        }
        if (cairo_surface_t* ticon = cache.get_icon(tb.win.xid, tb.win.wm_class, tb.win.wm_instance)) {
            if (tr.w > 36.0 * s) {
                int iw = cairo_image_surface_get_width(ticon);
                int ih = cairo_image_surface_get_height(ticon);
                double target = 12.0 * s;
                if (iw > 0 && ih > 0) {
                    double sc = target / std::max(iw, ih);
                    cairo_save(cr);
                    cairo_translate(cr, cx, tr.y + (tr.h - ih * sc) * 0.5);
                    cairo_scale(cr, sc, sc);
                    cairo_set_source_surface(cr, ticon, 0.0, 0.0);
                    cairo_paint_with_alpha(cr, ta);
                    cairo_restore(cr);
                    cx += target + 4.0 * s;
                }
            }
        }
        double tw = tr.x + tr.w - right_pad - cx;
        if (tw > 8.0) {
            Color tc = (is_disp || is_tab_hover) ? cfg.text_primary : cfg.text_secondary;
            draw_text(cr, tb.win.title, cfg.font_family, 10.5 * s, is_disp,
                      tc, cx, tr.y, tw, tr.h, AlignH::Left, ta);
        }

        if (is_tab_hover && tb.close_btn_rect.w > 0.0) {
            Rect tcb = tb.close_btn_rect;
            tcb.y -= scroll_offset;
            draw_close_button(cr, cfg, tcb, s * 0.85, state.hovered_close, ta);
        }

        // Tab-bar reorder insertion bar
        if (state.dragging && state.drop_reorder_tab &&
            state.drop_target_con_id == tb.win.con_id &&
            state.drop_edge != DropEdge::Unset) {
            draw_drop_edge_bar(cr, cfg, tr, state.drop_edge, s);
        }
    }

    // Divider below tab bar
    set_color(cr, cfg.border, 0.85 * group_alpha);
    cairo_set_line_width(cr, 1.0);
    double sep_y = std::floor(prev.y) + 0.5;
    cairo_move_to(cr, bounds.x, sep_y);
    cairo_line_to(cr, bounds.x + bounds.w, sep_y);
    cairo_stroke(cr);

    bool is_drop_into_group = (is_drop_group && state.drop_edge == DropEdge::IntoGroup);
    if (is_drop_into_group) {
        // Highlight tab/stack bar + show a trailing `+` tab insertion slot
        set_color(cr, cfg.accent_hover, 0.22);
        cairo_rectangle(cr, tab_bar.x, tab_bar.y, tab_bar.w, tab_bar.h);
        cairo_fill(cr);

        double sw = stacked ? std::min(tab_bar.w * 0.35, 30.0 * s) : std::min(tab_bar.w * 0.22, 24.0 * s);
        double sh = stacked ? std::min(tab_bar.h * 0.45, 16.0 * s) : std::max(10.0, tab_bar.h - 4.0 * s);
        double sx = stacked ? (tab_bar.x + tab_bar.w - sw - 5.0 * s)
                            : (tab_bar.x + tab_bar.w - sw - 3.0 * s);
        double sy = stacked ? (tab_bar.y + tab_bar.h - sh - 2.0 * s)
                            : (tab_bar.y + (tab_bar.h - sh) * 0.5);
        set_color(cr, cfg.accent_hover, 0.95);
        path_rounded_rect(cr, sx, sy, sw, sh, 3.0 * s);
        cairo_fill(cr);
        draw_plus_icon(cr, Color{0.05, 0.06, 0.08, 1.0},
                       sx + sw * 0.5, sy + sh * 0.5, std::min(4.0 * s, sh * 0.32),
                       std::max(1.5, 1.8 * s));
    }

    // 2. Main preview area showing the displayed tab
    draw_tile_surface_and_caption(cr, cfg, dw, prev, s, prev_alpha, false, cache);

    if (is_hovered_group && state.hovered_tab_con_id == 0) {
        Rect pcb = grp.preview_close_btn_rect;
        pcb.y -= scroll_offset;
        draw_close_button(cr, cfg, pcb, s, state.hovered_preview_close, 1.0);
    }

    if (is_drop_group) {
        if (is_drop_into_group) {
            set_color(cr, cfg.accent_hover, 0.10);
            cairo_rectangle(cr, prev.x, prev.y, prev.w, prev.h);
            cairo_fill(cr);
        } else {
            draw_drop_edge_tint(cr, cfg, bounds, state.drop_edge);
        }
    }

    cairo_restore(cr);

    // Outer container border
    Color bcol = cfg.border;
    double blw = 1.0;
    if (is_drop_group) {
        bcol = cfg.accent_hover;
        blw = 2.0;
    } else if (any_urgent) {
        bcol = cfg.accent_urgent;
        blw = 2.0;
    } else if (is_hovered_group) {
        bcol = cfg.accent_hover;
        blw = 1.5;
    } else if (any_focused || any_selected) {
        bcol = cfg.border_focused;
        blw = 2.0;
    }
    set_color(cr, bcol, group_alpha);
    stroke_crisp_rect(cr, bounds.x, bounds.y, bounds.w, bounds.h, cfg.corner_radius, blw);

    if (is_drop_group && !is_drop_into_group) {
        draw_drop_edge_bar(cr, cfg, bounds, state.drop_edge, s);
    }
}

void draw_scratchpad_chip(cairo_t* cr,
                          const Config& cfg,
                          const TileBox& tb,
                          const LayoutResult& layout,
                          const RenderState& state,
                          WindowCaptureCache& cache) {
    double s = layout.ui_scale;
    const WindowInfo& w = tb.win;
    const Rect& r = tb.rect;
    bool match = matches_filter(w, state.filter_query);
    double alpha = match ? 1.0 : 0.25;
    bool hovered = (state.hovered_con_id == w.con_id && !state.dragging);
    bool selected = (state.selected_con_id == w.con_id);

    set_color(cr, hovered ? cfg.card_bg_focused : cfg.tile_bg, alpha);
    path_rounded_rect(cr, r.x, r.y, r.w, r.h, cfg.corner_radius);
    cairo_fill(cr);

    Color bc = hovered ? cfg.accent_hover : (selected ? cfg.border_focused : cfg.border);
    set_color(cr, bc, alpha);
    stroke_crisp_rect(cr, r.x, r.y, r.w, r.h, cfg.corner_radius, (hovered || selected) ? 1.5 : 1.0);

    double cx = r.x + 7.0 * s;
    if (cairo_surface_t* icon = cache.get_icon(w.xid, w.wm_class, w.wm_instance)) {
        int iw = cairo_image_surface_get_width(icon);
        int ih = cairo_image_surface_get_height(icon);
        double target = 13.0 * s;
        if (iw > 0 && ih > 0) {
            double sc = target / std::max(iw, ih);
            cairo_save(cr);
            cairo_translate(cr, cx, r.y + (r.h - ih * sc) * 0.5);
            cairo_scale(cr, sc, sc);
            cairo_set_source_surface(cr, icon, 0.0, 0.0);
            cairo_paint_with_alpha(cr, alpha);
            cairo_restore(cr);
            cx += target + 5.0 * s;
        }
    }

    double tw = std::max(10.0, r.x + r.w - 6.0 * s - cx);
    draw_text(cr, w.title, cfg.font_family, 11.0 * s, false,
              cfg.text_primary, cx, r.y, tw, r.h, AlignH::Left, alpha);
}

void draw_context_menu(cairo_t* cr,
                       const Config& cfg,
                       const ContextMenuState& menu,
                       double s) {
    if (!menu.open) return;

    const Rect& b = menu.bounds;
    set_color(cr, Color{0.09, 0.10, 0.12, 0.97});
    path_rounded_rect(cr, b.x, b.y, b.w, b.h, cfg.corner_radius);
    cairo_fill(cr);

    set_color(cr, cfg.border_focused, 0.85);
    stroke_crisp_rect(cr, b.x, b.y, b.w, b.h, cfg.corner_radius, 1.0);

    // Menu header showing window class/title
    double hdr_h = 26.0 * s;
    std::string hdr = !menu.target.wm_class.empty() ? menu.target.wm_class : menu.target.title;
    draw_text(cr, hdr, cfg.mono_font_family, 10.5 * s, true,
              cfg.text_muted, b.x + 12.0 * s, b.y + 3.0 * s, b.w - 24.0 * s, hdr_h - 4.0 * s);

    set_color(cr, cfg.border, 0.7);
    cairo_set_line_width(cr, 1.0);
    double ly = std::floor(b.y + hdr_h) + 0.5;
    cairo_move_to(cr, b.x + 1.0, ly);
    cairo_line_to(cr, b.x + b.w - 1.0, ly);
    cairo_stroke(cr);

    for (size_t i = 0; i < menu.items.size(); ++i) {
        const auto& item = menu.items[i];
        bool hovered = (static_cast<int>(i) == menu.hovered_index);
        bool is_pill = (item.action == MenuAction::MoveWorkspace ||
                        item.action == MenuAction::MoveNewWorkspace);

        if (is_pill) {
            Color bg = hovered ? cfg.badge_active_bg
                               : (item.active ? cfg.card_bg_focused : cfg.tile_bg);
            set_color(cr, bg);
            path_rounded_rect(cr, item.rect.x, item.rect.y, item.rect.w, item.rect.h,
                              std::min(cfg.corner_radius, 2.0));
            cairo_fill(cr);

            Color bc = hovered ? cfg.accent_hover
                               : (item.active ? cfg.border_focused : cfg.border);
            set_color(cr, bc);
            stroke_crisp_rect(cr, item.rect.x, item.rect.y, item.rect.w, item.rect.h,
                              std::min(cfg.corner_radius, 2.0), 1.0);

            draw_text(cr, item.label, cfg.mono_font_family, 10.5 * s, item.active,
                      hovered || item.active ? cfg.text_primary : cfg.text_secondary,
                      item.rect.x, item.rect.y, item.rect.w, item.rect.h, AlignH::Center);
        } else {
            if (hovered) {
                set_color(cr, item.danger ? Color{cfg.accent_danger.r, cfg.accent_danger.g,
                                                  cfg.accent_danger.b, 0.25}
                                          : Color{cfg.border_focused.r, cfg.border_focused.g,
                                                  cfg.border_focused.b, 0.28});
                path_rounded_rect(cr, item.rect.x, item.rect.y, item.rect.w, item.rect.h,
                                  cfg.corner_radius);
                cairo_fill(cr);
            }
            Color tc = item.danger ? (hovered ? Color{0.96, 0.65, 0.65, 1.0} : Color{0.85, 0.45, 0.45, 1.0})
                                   : (hovered ? cfg.text_primary : cfg.text_secondary);
            draw_text(cr, item.label, cfg.font_family, 11.5 * s, false,
                      tc, item.rect.x + 10.0 * s, item.rect.y,
                      item.rect.w - 20.0 * s, item.rect.h);
        }
    }

    // Label for workspace pills row if first pill exists
    for (const auto& item : menu.items) {
        if (item.action == MenuAction::MoveWorkspace ||
            item.action == MenuAction::MoveNewWorkspace) {
            draw_text(cr, "Workspace", cfg.font_family, 10.5 * s, false,
                      cfg.text_muted, b.x + 12.0 * s, item.rect.y - 20.0 * s,
                      b.w - 24.0 * s, 18.0 * s);
            break;
        }
    }
}

}  // namespace

const TileBox* resolve_group_displayed_tab(const ContainerGroupBox& group,
                                           const RenderState& state) {
    if (group.tab_tiles.empty()) return nullptr;

    auto it = state.preview_tab_by_group.find(group.group_id);
    if (it != state.preview_tab_by_group.end()) {
        for (const auto& tb : group.tab_tiles) {
            if (tb.win.con_id == it->second) return &tb;
        }
    }

    const TileBox* active_tab = nullptr;
    for (const auto& tb : group.tab_tiles) {
        if (tb.win.group_active) {
            active_tab = &tb;
            break;
        }
    }
    if (!active_tab) active_tab = &group.tab_tiles[0];

    if (!state.filter_query.empty() && !matches_filter(active_tab->win, state.filter_query)) {
        for (const auto& tb : group.tab_tiles) {
            if (matches_filter(tb.win, state.filter_query)) return &tb;
        }
    }
    return active_tab;
}

void build_context_menu(ContextMenuState& menu,
                        const DesktopSnapshot& snap,
                        const WindowInfo& target,
                        double click_x,
                        double click_y,
                        double screen_w,
                        double screen_h,
                        double s) {
    menu.open = true;
    menu.target = target;
    menu.hovered_index = -1;
    menu.items.clear();

    double menu_w = 246.0 * s;
    double row_h = 28.0 * s;
    double hdr_h = 26.0 * s;
    double pad_x = 6.0 * s;
    double pill_size = 24.0 * s;
    double pill_gap = 4.0 * s;

    // Collect workspace numbers/names for inline move pills (1..9 + active workspaces + next_free)
    std::vector<std::pair<std::string, bool>> ws_pills;
    for (int n = 1; n <= 9; ++n) {
        std::string ns = std::to_string(n);
        bool exists = false;
        for (const auto& ws : snap.workspaces) {
            if (ws.num == n || ws.name == ns) {
                exists = true;
                break;
            }
        }
        if (exists || n <= 5) {
            ws_pills.emplace_back(ns, target.workspace_name == ns);
        }
    }
    int pill_cols = 7;
    int pill_rows = static_cast<int>((ws_pills.size() + 1 + pill_cols - 1) / pill_cols);

    double total_h = hdr_h + 6.0 * s + 5.0 * row_h + 24.0 * s +
                     pill_rows * (pill_size + pill_gap) + 8.0 * s + row_h + 8.0 * s;

    double mx = std::clamp(click_x, 8.0 * s, std::max(8.0 * s, screen_w - menu_w - 8.0 * s));
    double my = std::clamp(click_y, 8.0 * s, std::max(8.0 * s, screen_h - total_h - 8.0 * s));
    menu.x = mx;
    menu.y = my;
    menu.bounds = {mx, my, menu_w, total_h};

    double y = my + hdr_h + 4.0 * s;
    auto add_row = [&](MenuAction act, const std::string& label, bool danger = false) {
        menu.items.push_back({act, "", {mx + pad_x, y, menu_w - pad_x * 2.0, row_h}, label, danger, false});
        y += row_h;
    };

    add_row(MenuAction::Focus, "Focus Window");
    add_row(MenuAction::ToggleFloating, target.floating ? "Tile Window" : "Float Window");
    add_row(MenuAction::ToggleSticky, target.sticky ? "Unpin Sticky" : "Pin Sticky (All WS)");
    add_row(MenuAction::ToggleFullscreen, target.fullscreen ? "Exit Fullscreen" : "Fullscreen");
    add_row(MenuAction::ToggleScratchpad,
            target.in_scratchpad ? "Show from Scratchpad" : "Move to Scratchpad");

    y += 22.0 * s;  // space for "Move to Workspace" label
    double px_start = mx + 12.0 * s;
    for (size_t i = 0; i < ws_pills.size(); ++i) {
        int r = static_cast<int>(i) / pill_cols;
        int c = static_cast<int>(i) % pill_cols;
        Rect pr{
            px_start + c * (pill_size + pill_gap),
            y + r * (pill_size + pill_gap),
            pill_size,
            pill_size,
        };
        menu.items.push_back({MenuAction::MoveWorkspace, ws_pills[i].first, pr,
                              ws_pills[i].first, false, ws_pills[i].second});
    }
    // "+N" fresh workspace pill
    size_t idx = ws_pills.size();
    int r = static_cast<int>(idx) / pill_cols;
    int c = static_cast<int>(idx) % pill_cols;
    std::string next_ws = std::to_string(snap.next_free_ws_num);
    Rect plus_r{
        px_start + c * (pill_size + pill_gap),
        y + r * (pill_size + pill_gap),
        pill_size + 8.0 * s,
        pill_size,
    };
    menu.items.push_back({MenuAction::MoveNewWorkspace, next_ws, plus_r,
                          "+" + next_ws, false, false});

    y += pill_rows * (pill_size + pill_gap) + 8.0 * s;
    add_row(MenuAction::CloseWindow, "Close Window", true);
}

void render_overview(cairo_t* cr,
                     const Config& cfg,
                     const DesktopSnapshot& snap,
                     const LayoutResult& layout,
                     const RenderState& state,
                     WindowCaptureCache& cache) {
    double s = layout.ui_scale;

    // 1. Clear & draw translucent dark backdrop
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    set_color(cr, cfg.backdrop);
    cairo_paint(cr);
    cairo_restore(cr);

    // 2. Top header bar
    set_color(cr, cfg.header_bg);
    cairo_rectangle(cr, layout.header_rect.x, layout.header_rect.y,
                    layout.header_rect.w, layout.header_rect.h);
    cairo_fill(cr);

    set_color(cr, cfg.border, 0.85);
    cairo_set_line_width(cr, 1.0);
    double hy = std::floor(layout.header_rect.y + layout.header_rect.h) - 0.5;
    cairo_move_to(cr, 0.0, hy);
    cairo_line_to(cr, layout.width, hy);
    cairo_stroke(cr);

    double pad_x = 22.0 * s;
    draw_text(cr, "i3tileview", cfg.mono_font_family, 12.0 * s, true,
              cfg.text_primary, pad_x, 0.0, 92.0 * s, layout.header_rect.h);

    // Compact icon + numeric counters (replaces prose stats)
    double stat_x = pad_x + 92.0 * s;
    double icon_sz = 10.0 * s;
    double icon_y = (layout.header_rect.h - icon_sz) * 0.5;
    draw_ws_grid_icon(cr, stat_x, icon_y, icon_sz, cfg.text_muted);
    draw_text(cr, std::to_string(snap.workspaces.size()), cfg.mono_font_family, 11.0 * s, false,
              cfg.text_muted, stat_x + icon_sz + 5.0 * s, 0.0, 28.0 * s, layout.header_rect.h);

    double win_stat_x = stat_x + icon_sz + 32.0 * s;
    draw_window_icon(cr, win_stat_x, icon_y, icon_sz, 1.0, cfg.text_muted);
    draw_text(cr, std::to_string(snap.total_window_count()), cfg.mono_font_family, 11.0 * s, false,
              cfg.text_muted, win_stat_x + icon_sz + 5.0 * s, 0.0, 32.0 * s, layout.header_rect.h);

    // Centered search pill (visual input affordance instead of instructional text)
    if (layout.width > 640.0 * s) {
        double fw = std::min(280.0 * s, layout.width * 0.28);
        double fh = 24.0 * s;
        double fx = (layout.width - fw) * 0.5;
        double fy = (layout.header_rect.h - fh) * 0.5;
        bool active_filter = !state.filter_query.empty();

        set_color(cr, cfg.tile_bg, active_filter ? 1.0 : 0.70);
        path_rounded_rect(cr, fx, fy, fw, fh, cfg.corner_radius);
        cairo_fill(cr);

        set_color(cr, active_filter ? cfg.border_focused : cfg.border, active_filter ? 1.0 : 0.75);
        stroke_crisp_rect(cr, fx, fy, fw, fh, cfg.corner_radius, 1.0);

        draw_search_icon(cr, fx + 13.0 * s, fy + fh * 0.5, 5.2 * s, 1.3,
                         active_filter ? cfg.accent_hover : cfg.text_muted);

        if (active_filter) {
            draw_text(cr, state.filter_query, cfg.mono_font_family, 11.5 * s, false,
                      cfg.text_primary, fx + 24.0 * s, fy, fw - 34.0 * s, fh);
        } else {
            // Subtle keycap "/" badge on the right end of search pill
            double kw = 16.0 * s;
            double kh = 15.0 * s;
            double kx = fx + fw - kw - 5.0 * s;
            double ky = fy + (fh - kh) * 0.5;
            set_color(cr, cfg.card_bg, 0.9);
            path_rounded_rect(cr, kx, ky, kw, kh, 2.0);
            cairo_fill(cr);
            set_color(cr, cfg.border, 0.75);
            stroke_crisp_rect(cr, kx, ky, kw, kh, 2.0, 1.0);
            draw_text(cr, "/", cfg.mono_font_family, 9.5 * s, false,
                      cfg.text_muted, kx, ky, kw, kh, AlignH::Center);
        }
    }

    // Header mode toggle [ Topology | Grid ]
    {
        const Rect& rt = layout.mode_topology_rect;
        const Rect& rg = layout.mode_grid_rect;
        bool is_topo = (layout.mode == ViewMode::Topology);

        set_color(cr, is_topo ? cfg.badge_active_bg : cfg.tile_bg);
        path_rounded_rect(cr, rt.x, rt.y, rt.w, rt.h, cfg.corner_radius);
        cairo_fill(cr);

        set_color(cr, !is_topo ? cfg.badge_active_bg : cfg.tile_bg);
        path_rounded_rect(cr, rg.x, rg.y, rg.w, rg.h, cfg.corner_radius);
        cairo_fill(cr);

        set_color(cr, state.hovered_mode_topology || state.hovered_mode_grid ? cfg.accent_hover : cfg.border);
        stroke_crisp_rect(cr, rt.x, rt.y, rt.w + rg.w, rt.h, cfg.corner_radius, 1.0);

        draw_text(cr, "Topology", cfg.mono_font_family, 10.5 * s, is_topo,
                  is_topo ? cfg.text_primary : cfg.text_secondary,
                  rt.x, rt.y, rt.w, rt.h, AlignH::Center);
        draw_text(cr, "Grid", cfg.mono_font_family, 10.5 * s, !is_topo,
                  !is_topo ? cfg.text_primary : cfg.text_secondary,
                  rg.x, rg.y, rg.w, rg.h, AlignH::Center);
    }

    // 3. Main Viewport (clipped, scrolled)
    cairo_save(cr);
    cairo_rectangle(cr, layout.viewport_rect.x, layout.viewport_rect.y,
                    layout.viewport_rect.w, layout.viewport_rect.h);
    cairo_clip(cr);

    if (layout.mode == ViewMode::Topology) {
        for (const auto& wb : layout.workspaces) {
            Rect card = wb.card_rect;
            card.y -= state.scroll_y;
            if (card.y + card.h < layout.viewport_rect.y - 4.0 ||
                card.y > layout.viewport_rect.y + layout.viewport_rect.h + 4.0) {
                continue;
            }

            bool is_drop_ws = (state.dragging && state.drop_kind == DropKind::MoveWorkspace &&
                               state.drop_ws_name == wb.ws.name);
            bool is_ws_hover = (!state.dragging && state.hovered_ws_name == wb.ws.name);

            set_color(cr, wb.ws.focused ? cfg.card_bg_focused : cfg.card_bg);
            path_rounded_rect(cr, card.x, card.y, card.w, card.h, cfg.corner_radius);
            cairo_fill(cr);

            // Top focused accent bar (2px)
            if (wb.ws.focused) {
                set_color(cr, cfg.border_focused);
                cairo_rectangle(cr, card.x, card.y, card.w, std::max(2.0, 2.0 * s));
                cairo_fill(cr);
            }

            Color cborder = is_drop_ws ? cfg.accent_hover
                                       : (wb.ws.urgent ? cfg.accent_urgent
                                                       : (is_ws_hover ? cfg.accent_hover
                                                                      : (wb.ws.focused ? cfg.border_focused : cfg.border)));
            set_color(cr, cborder);
            stroke_crisp_rect(cr, card.x, card.y, card.w, card.h, cfg.corner_radius,
                              (is_drop_ws || wb.ws.focused) ? 1.5 : 1.0);

            // Workspace header
            Rect hdr = wb.header_rect;
            hdr.y -= state.scroll_y;
            double hx = hdr.x + 10.0 * s;

            std::string badge = (wb.ws.num > 0) ? std::to_string(wb.ws.num) : wb.ws.name;
            double bw = std::max(22.0 * s, static_cast<double>(badge.size()) * 8.0 * s + 10.0 * s);
            double bh = 18.0 * s;
            double by = hdr.y + (hdr.h - bh) * 0.5 + 1.0;

            set_color(cr, wb.ws.focused ? cfg.badge_active_bg : cfg.tile_bg);
            path_rounded_rect(cr, hx, by, bw, bh, std::min(cfg.corner_radius, 2.0));
            cairo_fill(cr);
            set_color(cr, wb.ws.focused ? cfg.border_focused : cfg.border);
            stroke_crisp_rect(cr, hx, by, bw, bh, std::min(cfg.corner_radius, 2.0), 1.0);

            draw_text(cr, badge, cfg.mono_font_family, 10.5 * s, true,
                      wb.ws.focused ? cfg.text_primary : cfg.text_secondary,
                      hx, by, bw, bh, AlignH::Center);
            hx += bw + 8.0 * s;

            if (wb.ws.name != badge) {
                draw_text(cr, wb.ws.name, cfg.font_family, 11.0 * s, wb.ws.focused,
                          cfg.text_secondary, hx, hdr.y, 140.0 * s, hdr.h);
            } else if (snap.outputs.size() > 1 && !wb.ws.output.empty()) {
                draw_text(cr, wb.ws.output, cfg.mono_font_family, 10.0 * s, false,
                          cfg.text_muted, hx, hdr.y, 120.0 * s, hdr.h);
            }

            size_t wcount = wb.ws.tiled_windows.size() + wb.ws.floating_windows.size();
            char cnt_buf[32];
            std::snprintf(cnt_buf, sizeof(cnt_buf), "%zu", wcount);
            draw_text(cr, cnt_buf, cfg.mono_font_family, 10.5 * s, false,
                      cfg.text_muted, hdr.x + hdr.w - 48.0 * s, hdr.y,
                      38.0 * s, hdr.h, AlignH::Right);

            // Subtle header divider
            set_color(cr, cfg.border, 0.55);
            cairo_set_line_width(cr, 1.0);
            double hly = std::floor(hdr.y + hdr.h) + 0.5;
            cairo_move_to(cr, card.x + 1.0, hly);
            cairo_line_to(cr, card.x + card.w - 1.0, hly);
            cairo_stroke(cr);

            if (wb.tiles.empty() && wb.groups.empty()) {
                Rect cv = wb.canvas_rect;
                cv.y -= state.scroll_y;
                double inset = 10.0 * s;
                if (cv.w > inset * 2.0 + 16.0 && cv.h > inset * 2.0 + 16.0) {
                    set_color(cr, is_drop_ws ? cfg.accent_hover : cfg.border, is_drop_ws ? 0.90 : 0.45);
                    draw_dashed_rounded_rect(cr, cv.x + inset, cv.y + inset,
                                             cv.w - inset * 2.0, cv.h - inset * 2.0,
                                             cfg.corner_radius, 5.0 * s, 4.0 * s,
                                             is_drop_ws ? 1.5 : 1.0);
                    draw_plus_glyph(cr, cv.x + cv.w * 0.5, cv.y + cv.h * 0.5,
                                    9.0 * s, is_drop_ws ? 1.8 : 1.4,
                                    is_drop_ws ? cfg.accent_hover : cfg.text_muted);
                }
            } else {
                for (const auto& grp : wb.groups) {
                    draw_container_group(cr, cfg, grp, layout, state, cache, state.scroll_y);
                }
                for (const auto& tb : wb.tiles) {
                    draw_tile(cr, cfg, tb, layout, state, cache, state.scroll_y, false);
                }
            }

            if (is_drop_ws) {
                if (state.drop_target_con_id == 0 && state.drop_group_id == 0) {
                    set_color(cr, cfg.accent_hover, 0.12);
                    path_rounded_rect(cr, card.x, card.y, card.w, card.h, cfg.corner_radius);
                    cairo_fill(cr);
                }
                set_color(cr, cfg.accent_hover);
                stroke_crisp_rect(cr, card.x, card.y, card.w, card.h, cfg.corner_radius, 2.0);
            }
        }
    } else {
        // Uniform Grid mode
        for (const auto& wb : layout.workspaces) {
            for (const auto& tb : wb.tiles) {
                draw_tile(cr, cfg, tb, layout, state, cache, state.scroll_y, true);
            }
        }
        if (layout.all_tiles.empty()) {
            double gw = 72.0 * s;
            double gh = 48.0 * s;
            double gx = layout.viewport_rect.x + (layout.viewport_rect.w - gw) * 0.5;
            double gy = layout.viewport_rect.y + (layout.viewport_rect.h - gh) * 0.5;
            set_color(cr, cfg.border, 0.55);
            draw_dashed_rounded_rect(cr, gx, gy, gw, gh, cfg.corner_radius, 5.0 * s, 4.0 * s, 1.2);
        }
    }

    // Subtle scrollbar if needed
    if (layout.max_scroll > 1.0) {
        double track_h = layout.viewport_rect.h - 16.0 * s;
        double thumb_h = std::max(28.0 * s,
                                  track_h * (layout.viewport_rect.h / layout.content_height));
        double ratio = state.scroll_y / layout.max_scroll;
        double thumb_y = layout.viewport_rect.y + 8.0 * s + ratio * (track_h - thumb_h);
        set_color(cr, cfg.border_focused, 0.65);
        cairo_rectangle(cr, layout.width - 5.0 * s, thumb_y, 3.0 * s, thumb_h);
        cairo_fill(cr);
    }

    cairo_restore(cr);

    // 4. Bottom dock bar (Scratchpad + New Workspace)
    set_color(cr, cfg.header_bg);
    cairo_rectangle(cr, layout.dock_rect.x, layout.dock_rect.y,
                    layout.dock_rect.w, layout.dock_rect.h);
    cairo_fill(cr);

    set_color(cr, cfg.border, 0.85);
    cairo_set_line_width(cr, 1.0);
    double dy = std::floor(layout.dock_rect.y) + 0.5;
    cairo_move_to(cr, 0.0, dy);
    cairo_line_to(cr, layout.width, dy);
    cairo_stroke(cr);

    // Scratchpad zone
    {
        const Rect& sr = layout.scratchpad_zone_rect;
        bool drop_sp = (state.dragging && state.drop_kind == DropKind::MoveScratchpad);
        bool hover_sp = (state.hovered_scratchpad && !state.dragging);

        set_color(cr, drop_sp ? Color{cfg.accent_hover.r, cfg.accent_hover.g, cfg.accent_hover.b, 0.14}
                              : cfg.card_bg);
        path_rounded_rect(cr, sr.x, sr.y, sr.w, sr.h, cfg.corner_radius);
        cairo_fill(cr);

        set_color(cr, (drop_sp || hover_sp) ? cfg.accent_hover : cfg.border);
        stroke_crisp_rect(cr, sr.x, sr.y, sr.w, sr.h, cfg.corner_radius, drop_sp ? 1.5 : 1.0);

        Color label_col = drop_sp ? cfg.accent_hover : cfg.text_muted;
        draw_tray_icon(cr, sr.x + 16.0 * s, sr.y + sr.h * 0.5, 11.0 * s, 1.3, label_col);
        draw_text(cr, "Scratchpad", cfg.mono_font_family, 10.5 * s, false,
                  label_col, sr.x + 26.0 * s, sr.y, 76.0 * s, sr.h);

        if (layout.scratchpad_chips.empty()) {
            double slot_x = sr.x + 104.0 * s;
            double slot_y = sr.y + 4.0 * s;
            double slot_w = std::max(24.0 * s, sr.w - 110.0 * s);
            double slot_h = std::max(12.0 * s, sr.h - 8.0 * s);
            if (drop_sp) {
                set_color(cr, cfg.accent_hover, 0.12);
                path_rounded_rect(cr, slot_x, slot_y, slot_w, slot_h, std::min(cfg.corner_radius, 2.0));
                cairo_fill(cr);
            }
            set_color(cr, drop_sp ? cfg.accent_hover : cfg.border, drop_sp ? 0.90 : 0.45);
            draw_dashed_rounded_rect(cr, slot_x, slot_y, slot_w, slot_h,
                                     std::min(cfg.corner_radius, 2.0),
                                     4.0 * s, 4.0 * s, drop_sp ? 1.5 : 1.0);
            draw_tray_icon(cr, slot_x + slot_w * 0.5, slot_y + slot_h * 0.5,
                           10.0 * s, 1.3, drop_sp ? cfg.accent_hover : cfg.text_muted);
        } else {
            for (const auto& chip : layout.scratchpad_chips) {
                draw_scratchpad_chip(cr, cfg, chip, layout, state, cache);
            }
        }
    }

    // + WS N zone
    {
        const Rect& nr = layout.new_ws_zone_rect;
        bool drop_nw = (state.dragging && state.drop_kind == DropKind::MoveNewWorkspace);
        bool hover_nw = (state.hovered_new_ws && !state.dragging);

        set_color(cr, drop_nw ? Color{cfg.accent_hover.r, cfg.accent_hover.g, cfg.accent_hover.b, 0.18}
                              : (hover_nw ? cfg.card_bg_focused : cfg.card_bg));
        path_rounded_rect(cr, nr.x, nr.y, nr.w, nr.h, cfg.corner_radius);
        cairo_fill(cr);

        set_color(cr, (drop_nw || hover_nw) ? cfg.accent_hover : cfg.border);
        stroke_crisp_rect(cr, nr.x, nr.y, nr.w, nr.h, cfg.corner_radius, drop_nw ? 1.5 : 1.0);

        char nbuf[32];
        std::snprintf(nbuf, sizeof(nbuf), "+ WS %d", snap.next_free_ws_num);
        draw_text(cr, nbuf, cfg.mono_font_family, 11.0 * s, true,
                  (drop_nw || hover_nw) ? cfg.accent_hover : cfg.text_secondary,
                  nr.x, nr.y, nr.w, nr.h, AlignH::Center);
    }

    // 5. Drag floating preview
    if (state.dragging) {
        double pw = std::clamp(state.drag_source_rect.w * 0.72, 130.0 * s, 260.0 * s);
        double ph = std::clamp(state.drag_source_rect.h * 0.72, 72.0 * s, 160.0 * s);
        double px = state.drag_cursor_x - pw * 0.5;
        double py = state.drag_cursor_y - ph * 0.5;

        cairo_save(cr);
        set_color(cr, cfg.card_bg_focused, 0.92);
        path_rounded_rect(cr, px, py, pw, ph, cfg.corner_radius);
        cairo_fill(cr);

        if (cairo_surface_t* thumb = cfg.enable_thumbnails ? cache.get_thumbnail(state.drag_win.xid) : nullptr) {
            int tw = cairo_image_surface_get_width(thumb);
            int th = cairo_image_surface_get_height(thumb);
            if (tw > 0 && th > 0) {
                double sc = std::min(pw / tw, (ph - 22.0 * s) / th);
                double dw = tw * sc;
                double dh = th * sc;
                cairo_save(cr);
                cairo_translate(cr, px + (pw - dw) * 0.5, py + (ph - 22.0 * s - dh) * 0.5);
                cairo_scale(cr, sc, sc);
                cairo_set_source_surface(cr, thumb, 0.0, 0.0);
                cairo_paint_with_alpha(cr, 0.85);
                cairo_restore(cr);
            }
        }

        draw_text(cr, state.drag_win.title, cfg.font_family, 10.5 * s, true,
                  cfg.text_primary, px + 8.0 * s, py + ph - 22.0 * s, pw - 16.0 * s, 20.0 * s);

        set_color(cr, cfg.accent_hover);
        stroke_crisp_rect(cr, px, py, pw, ph, cfg.corner_radius, 1.5);
        cairo_restore(cr);
    }

    // 6. Right-click Context Menu
    draw_context_menu(cr, cfg, state.menu, s);
}

}  // namespace i3tv
