#include "layout.hpp"

#include <algorithm>
#include <cmath>

namespace i3tv {
namespace {

void choose_grid_dims(size_t count, double avail_w, double avail_h, int& cols, int& rows) {
    if (count <= 1) {
        cols = 1;
        rows = 1;
    } else if (count == 2) {
        if (avail_w >= avail_h) {
            cols = 2;
            rows = 1;
        } else {
            cols = 1;
            rows = 2;
        }
    } else if (count == 3) {
        if (avail_w >= avail_h * 1.25) {
            cols = 3;
            rows = 1;
        } else {
            cols = 2;
            rows = 2;
        }
    } else if (count == 4) {
        cols = 2;
        rows = 2;
    } else if (count <= 6) {
        if (avail_w >= avail_h) {
            cols = 3;
            rows = 2;
        } else {
            cols = 2;
            rows = 3;
        }
    } else if (count <= 9) {
        cols = 3;
        rows = 3;
    } else {
        cols = (avail_w >= avail_h) ? 3 : 2;
        rows = static_cast<int>((count + static_cast<size_t>(cols) - 1) / static_cast<size_t>(cols));
    }
}

TileBox make_tile_box(const WindowInfo& win, const Rect& r, double s, bool is_chip = false) {
    TileBox tb;
    tb.win = win;
    tb.rect = r;
    tb.is_scratchpad_chip = is_chip;

    double btn = std::clamp(20.0 * s, 14.0, std::min(r.w, r.h) * 0.45);
    double pad = 4.0 * s;
    tb.close_btn_rect = {
        r.x + r.w - btn - pad,
        r.y + pad,
        btn,
        btn,
    };
    return tb;
}

TileBox make_tab_tile_box(const WindowInfo& win, const Rect& r, double s) {
    TileBox tb;
    tb.win = win;
    tb.rect = r;
    tb.is_tab_item = true;
    if (r.w >= 54.0 * s && r.h >= 14.0 * s) {
        double btn = std::clamp(13.0 * s, 10.0, r.h - 4.0 * s);
        double pad = 4.0 * s;
        tb.close_btn_rect = {
            r.x + r.w - btn - pad,
            r.y + (r.h - btn) * 0.5,
            btn,
            btn,
        };
    }
    return tb;
}

void layout_tiled_area(const std::vector<WindowInfo>& tiled_windows,
                       const Rect& tiled_area,
                       double tile_gap,
                       double s,
                       WorkspaceBox& wb) {
    std::vector<int64_t> group_order;
    std::vector<std::vector<WindowInfo>> group_buckets;

    for (const auto& w : tiled_windows) {
        bool is_grouped = (w.group_id != 0) &&
                          (w.container_kind == ContainerKind::Tabbed ||
                           w.container_kind == ContainerKind::Stacked);
        if (!is_grouped) {
            Rect tr{
                tiled_area.x + w.norm_rect.x * tiled_area.w + tile_gap,
                tiled_area.y + w.norm_rect.y * tiled_area.h + tile_gap,
                std::max(18.0 * s, w.norm_rect.w * tiled_area.w - tile_gap * 2.0),
                std::max(18.0 * s, w.norm_rect.h * tiled_area.h - tile_gap * 2.0),
            };
            wb.tiles.push_back(make_tile_box(w, tr, s));
            continue;
        }

        size_t idx = group_order.size();
        for (size_t i = 0; i < group_order.size(); ++i) {
            if (group_order[i] == w.group_id) {
                idx = i;
                break;
            }
        }
        if (idx == group_order.size()) {
            group_order.push_back(w.group_id);
            group_buckets.emplace_back();
        }
        group_buckets[idx].push_back(w);
    }

    for (size_t gi = 0; gi < group_buckets.size(); ++gi) {
        const auto& wins = group_buckets[gi];
        if (wins.empty()) continue;

        const Rect& gn = wins[0].group_norm_rect;
        Rect gb{
            tiled_area.x + gn.x * tiled_area.w + tile_gap,
            tiled_area.y + gn.y * tiled_area.h + tile_gap,
            std::max(36.0 * s, gn.w * tiled_area.w - tile_gap * 2.0),
            std::max(36.0 * s, gn.h * tiled_area.h - tile_gap * 2.0),
        };

        ContainerGroupBox grp;
        grp.group_id = group_order[gi];
        grp.kind = wins[0].container_kind;
        grp.bounds = gb;

        int k = static_cast<int>(wins.size());
        if (grp.kind == ContainerKind::Tabbed) {
            double tab_h = std::clamp(24.0 * s, 18.0 * s, gb.h * 0.28);
            grp.tab_bar_rect = {gb.x, gb.y, gb.w, tab_h};
            grp.preview_rect = {gb.x, gb.y + tab_h, gb.w, std::max(18.0 * s, gb.h - tab_h)};
            double tw = gb.w / static_cast<double>(std::max(1, k));
            for (int i = 0; i < k; ++i) {
                Rect tr{gb.x + i * tw, gb.y, tw, tab_h};
                grp.tab_tiles.push_back(make_tab_tile_box(wins[static_cast<size_t>(i)], tr, s));
            }
        } else {
            double row_h = std::clamp(19.0 * s, 13.0 * s, (gb.h * 0.48) / std::max(1, k));
            double bar_h = row_h * static_cast<double>(k);
            grp.tab_bar_rect = {gb.x, gb.y, gb.w, bar_h};
            grp.preview_rect = {gb.x, gb.y + bar_h, gb.w, std::max(18.0 * s, gb.h - bar_h)};
            for (int i = 0; i < k; ++i) {
                Rect tr{gb.x, gb.y + i * row_h, gb.w, row_h};
                grp.tab_tiles.push_back(make_tab_tile_box(wins[static_cast<size_t>(i)], tr, s));
            }
        }

        double pbtn = std::clamp(20.0 * s, 14.0,
                                 std::min(grp.preview_rect.w, grp.preview_rect.h) * 0.45);
        double ppad = 4.0 * s;
        grp.preview_close_btn_rect = {
            grp.preview_rect.x + grp.preview_rect.w - pbtn - ppad,
            grp.preview_rect.y + ppad,
            pbtn,
            pbtn,
        };

        wb.groups.push_back(std::move(grp));
    }
}

void layout_floating_grid(const std::vector<WindowInfo>& wins,
                          const Rect& area,
                          double gap,
                          double s,
                          std::vector<TileBox>& out) {
    if (wins.empty() || area.w <= 4.0 || area.h <= 4.0) return;
    int n = static_cast<int>(wins.size());
    int cols = (n == 1) ? 1 : (n <= 4 && area.w > area.h * 1.3 ? n : std::min(n, 3));
    int rows = (n + cols - 1) / cols;

    double cell_w = (area.w - gap * (cols + 1)) / cols;
    double cell_h = (area.h - gap * (rows + 1)) / rows;
    cell_w = std::max(cell_w, 24.0 * s);
    cell_h = std::max(cell_h, 24.0 * s);

    for (int i = 0; i < n; ++i) {
        int r = i / cols;
        int c = i % cols;
        Rect tr{
            area.x + gap + c * (cell_w + gap),
            area.y + gap + r * (cell_h + gap),
            cell_w,
            cell_h,
        };
        out.push_back(make_tile_box(wins[static_cast<size_t>(i)], tr, s));
    }
}

}  // namespace

LayoutResult compute_layout(const DesktopSnapshot& snap,
                            ViewMode mode,
                            double width,
                            double height,
                            double dpi) {
    LayoutResult res;
    res.mode = mode;
    res.width = std::max(320.0, width);
    res.height = std::max(240.0, height);
    res.ui_scale = std::clamp(dpi / 96.0, 1.0, 2.5);
    double s = res.ui_scale;

    // 1. Header bar
    double header_h = 38.0 * s;
    res.header_rect = {0.0, 0.0, res.width, header_h};

    double toggle_w = 148.0 * s;
    double toggle_h = 24.0 * s;
    double outer_pad = 22.0 * s;
    double toggle_x = res.width - outer_pad - toggle_w;
    double toggle_y = (header_h - toggle_h) * 0.5;
    res.mode_topology_rect = {toggle_x, toggle_y, toggle_w * 0.54, toggle_h};
    res.mode_grid_rect = {toggle_x + toggle_w * 0.54, toggle_y, toggle_w * 0.46, toggle_h};

    // 2. Bottom dock bar
    double dock_h = 46.0 * s;
    res.dock_rect = {0.0, res.height - dock_h, res.width, dock_h};

    double new_ws_w = 128.0 * s;
    double dock_pad_x = outer_pad;
    double dock_pad_y = 7.0 * s;
    double zone_h = dock_h - dock_pad_y * 2.0;
    double dock_gap = 12.0 * s;

    res.new_ws_zone_rect = {
        res.width - dock_pad_x - new_ws_w,
        res.dock_rect.y + dock_pad_y,
        new_ws_w,
        zone_h,
    };
    res.scratchpad_zone_rect = {
        dock_pad_x,
        res.dock_rect.y + dock_pad_y,
        std::max(100.0, res.new_ws_zone_rect.x - dock_pad_x - dock_gap),
        zone_h,
    };

    // Scratchpad chips inside scratchpad_zone_rect
    if (!snap.scratchpad_windows.empty()) {
        double label_w = 100.0 * s;
        double chip_x = res.scratchpad_zone_rect.x + label_w;
        double chip_avail = std::max(0.0, res.scratchpad_zone_rect.x + res.scratchpad_zone_rect.w - chip_x - 8.0 * s);
        double chip_gap = 6.0 * s;
        size_t n = snap.scratchpad_windows.size();
        double max_chip_w = 190.0 * s;
        double chip_w = std::min(max_chip_w,
                                 std::max(72.0 * s, (chip_avail - chip_gap * (static_cast<double>(n) - 1)) / static_cast<double>(n)));
        double chip_h = zone_h - 6.0 * s;
        double chip_y = res.scratchpad_zone_rect.y + 3.0 * s;

        for (size_t i = 0; i < n; ++i) {
            if (chip_x + 48.0 * s > res.scratchpad_zone_rect.x + res.scratchpad_zone_rect.w) {
                break;
            }
            double w = std::min(chip_w, res.scratchpad_zone_rect.x + res.scratchpad_zone_rect.w - chip_x - 4.0 * s);
            Rect cr{chip_x, chip_y, w, chip_h};
            res.scratchpad_chips.push_back(make_tile_box(snap.scratchpad_windows[i], cr, s, true));
            chip_x += w + chip_gap;
        }
    }

    // 3. Main viewport
    res.viewport_rect = {
        0.0,
        header_h,
        res.width,
        std::max(100.0, res.height - header_h - dock_h),
    };

    double vp_pad_x = outer_pad;
    double vp_pad_y = 18.0 * s;
    double avail_w = std::max(120.0, res.viewport_rect.w - vp_pad_x * 2.0);
    double avail_h = std::max(100.0, res.viewport_rect.h - vp_pad_y * 2.0);

    if (mode == ViewMode::Topology) {
        size_t ws_count = snap.workspaces.size();
        if (ws_count > 0) {
            int cols = 1, rows = 1;
            choose_grid_dims(ws_count, avail_w, avail_h, cols, rows);

            double card_gap = 18.0 * s;
            double ws_hdr_h = 28.0 * s;
            double card_pad = 8.0 * s;

            double max_card_w = (avail_w - card_gap * (cols - 1)) / cols;
            int vis_rows = std::min(rows, 3);
            double max_card_h = (avail_h - card_gap * (vis_rows - 1)) / vis_rows;

            // Keep single workspace restrained instead of edge-to-edge full screen
            if (ws_count == 1) {
                max_card_w = std::min(max_card_w, avail_w * 0.84);
                max_card_h = std::min(max_card_h, avail_h * 0.88);
            }

            // Use dominant workspace aspect ratio so cards align on clean grid lines
            double ref_aspect = 16.0 / 10.0;
            for (const auto& ws : snap.workspaces) {
                if (ws.rect.w > 1.0 && ws.rect.h > 1.0) {
                    ref_aspect = std::clamp(ws.rect.w / ws.rect.h, 0.55, 2.3);
                    break;
                }
            }

            double inner_max_w = std::max(80.0, max_card_w - card_pad * 2.0);
            double inner_max_h = std::max(60.0, max_card_h - ws_hdr_h - card_pad * 2.0);
            double canvas_w = inner_max_w;
            double canvas_h = canvas_w / ref_aspect;
            if (canvas_h > inner_max_h) {
                canvas_h = inner_max_h;
                canvas_w = canvas_h * ref_aspect;
            }

            double card_w = canvas_w + card_pad * 2.0;
            double card_h = ws_hdr_h + canvas_h + card_pad * 2.0;

            double total_grid_w = cols * card_w + (cols - 1) * card_gap;
            double total_grid_h = rows * card_h + (rows - 1) * card_gap;

            double start_x = res.viewport_rect.x + (res.viewport_rect.w - total_grid_w) * 0.5;
            double start_y = res.viewport_rect.y + vp_pad_y;
            if (total_grid_h < avail_h) {
                start_y = res.viewport_rect.y + (res.viewport_rect.h - total_grid_h) * 0.5;
            }

            res.content_height = total_grid_h + vp_pad_y * 2.0;
            res.max_scroll = std::max(0.0, res.content_height - res.viewport_rect.h);

            for (size_t i = 0; i < ws_count; ++i) {
                int r = static_cast<int>(i) / cols;
                int c = static_cast<int>(i) % cols;

                // Center last row if incomplete and not scrolling
                double row_offset_x = 0.0;
                if (r == rows - 1) {
                    int items_in_last = static_cast<int>(ws_count) - r * cols;
                    if (items_in_last < cols && rows <= 3) {
                        double last_w = items_in_last * card_w + (items_in_last - 1) * card_gap;
                        row_offset_x = (total_grid_w - last_w) * 0.5;
                    }
                }

                const auto& ws = snap.workspaces[i];
                WorkspaceBox wb;
                wb.ws = ws;
                wb.card_rect = {
                    start_x + row_offset_x + c * (card_w + card_gap),
                    start_y + r * (card_h + card_gap),
                    card_w,
                    card_h,
                };
                wb.header_rect = {
                    wb.card_rect.x,
                    wb.card_rect.y,
                    wb.card_rect.w,
                    ws_hdr_h,
                };

                // Adjust inner canvas aspect if this workspace is vertical (e.g. portrait DP-2)
                double ws_aspect = ref_aspect;
                if (ws.rect.w > 1.0 && ws.rect.h > 1.0) {
                    ws_aspect = std::clamp(ws.rect.w / ws.rect.h, 0.5, 2.4);
                }
                double cw = canvas_w;
                double ch = cw / ws_aspect;
                if (ch > canvas_h) {
                    ch = canvas_h;
                    cw = ch * ws_aspect;
                }
                wb.canvas_rect = {
                    wb.card_rect.x + (wb.card_rect.w - cw) * 0.5,
                    wb.card_rect.y + ws_hdr_h + card_pad + (canvas_h - ch) * 0.5,
                    cw,
                    ch,
                };

                double tile_gap = 3.0 * s;
                bool has_tiled = !ws.tiled_windows.empty();
                bool has_float = !ws.floating_windows.empty();

                if (has_tiled && !has_float) {
                    layout_tiled_area(ws.tiled_windows, wb.canvas_rect, tile_gap, s, wb);
                } else if (has_tiled && has_float) {
                    double float_h = std::clamp(wb.canvas_rect.h * 0.26, 38.0 * s, 96.0 * s);
                    double tiled_h = std::max(40.0, wb.canvas_rect.h - float_h - tile_gap);
                    Rect tiled_area{
                        wb.canvas_rect.x,
                        wb.canvas_rect.y,
                        wb.canvas_rect.w,
                        tiled_h,
                    };
                    layout_tiled_area(ws.tiled_windows, tiled_area, tile_gap, s, wb);
                    Rect float_area{
                        wb.canvas_rect.x,
                        wb.canvas_rect.y + tiled_h + tile_gap,
                        wb.canvas_rect.w,
                        float_h,
                    };
                    layout_floating_grid(ws.floating_windows, float_area, tile_gap, s, wb.tiles);
                } else if (has_float) {
                    layout_floating_grid(ws.floating_windows, wb.canvas_rect, tile_gap, s, wb.tiles);
                }

                res.workspaces.push_back(std::move(wb));
            }
        }
    } else {
        // Uniform Grid Mode: flatten windows into clean uniform cards, still keeping
        // WorkspaceBox containers per workspace for consistent drag/drop & headers.
        std::vector<std::pair<size_t, WindowInfo>> items;
        for (size_t wi = 0; wi < snap.workspaces.size(); ++wi) {
            WorkspaceBox wb;
            wb.ws = snap.workspaces[wi];
            res.workspaces.push_back(std::move(wb));
            for (const auto& w : snap.workspaces[wi].tiled_windows) {
                items.emplace_back(wi, w);
            }
            for (const auto& w : snap.workspaces[wi].floating_windows) {
                items.emplace_back(wi, w);
            }
        }

        size_t n = items.size();
        if (n > 0) {
            int cols = 1;
            if (n == 1) cols = 1;
            else if (n == 2) cols = (avail_w >= avail_h) ? 2 : 1;
            else if (n <= 6) cols = (avail_w >= avail_h) ? 3 : 2;
            else if (n <= 12) cols = (avail_w >= avail_h) ? 4 : 2;
            else cols = (avail_w >= avail_h) ? 4 : 3;

            int rows = static_cast<int>((n + static_cast<size_t>(cols) - 1) / static_cast<size_t>(cols));
            double gap = 14.0 * s;
            double max_w = (avail_w - gap * (cols - 1)) / cols;
            if (n == 1) max_w = std::min(max_w, avail_w * 0.56);
            else if (n == 2) max_w = std::min(max_w, avail_w * 0.44);

            int vis_rows = std::min(rows, 3);
            double max_h = (avail_h - gap * (vis_rows - 1)) / vis_rows;

            double card_w = max_w;
            double card_h = card_w / 1.55;
            if (card_h > max_h) {
                card_h = max_h;
                card_w = card_h * 1.55;
            }
            card_w = std::max(card_w, 160.0 * s);
            card_h = std::max(card_h, 110.0 * s);

            double total_w = cols * card_w + (cols - 1) * gap;
            double total_h = rows * card_h + (rows - 1) * gap;
            double start_x = res.viewport_rect.x + (res.viewport_rect.w - total_w) * 0.5;
            double start_y = res.viewport_rect.y + vp_pad_y;
            if (total_h < avail_h) {
                start_y = res.viewport_rect.y + (res.viewport_rect.h - total_h) * 0.5;
            }

            res.content_height = total_h + vp_pad_y * 2.0;
            res.max_scroll = std::max(0.0, res.content_height - res.viewport_rect.h);

            for (size_t i = 0; i < n; ++i) {
                int r = static_cast<int>(i) / cols;
                int c = static_cast<int>(i) % cols;
                double row_offset_x = 0.0;
                if (r == rows - 1) {
                    int rem = static_cast<int>(n) - r * cols;
                    if (rem < cols && rows <= 3) {
                        double last_w = rem * card_w + (rem - 1) * gap;
                        row_offset_x = (total_w - last_w) * 0.5;
                    }
                }
                Rect tr{
                    start_x + row_offset_x + c * (card_w + gap),
                    start_y + r * (card_h + gap),
                    card_w,
                    card_h,
                };
                auto& wb = res.workspaces[items[i].first];
                wb.tiles.push_back(make_tile_box(items[i].second, tr, s));
            }
        }
    }

    // Build flat pointer index after vectors are finalized (no further reallocations)
    for (const auto& wb : res.workspaces) {
        for (const auto& tb : wb.tiles) {
            res.all_tiles.push_back(&tb);
        }
        for (const auto& grp : wb.groups) {
            for (const auto& tab : grp.tab_tiles) {
                res.all_tiles.push_back(&tab);
            }
        }
    }
    for (const auto& chip : res.scratchpad_chips) {
        res.all_tiles.push_back(&chip);
    }

    return res;
}

const TileBox* hit_test_tile(const LayoutResult& layout, double px, double py, double scroll_y) {
    // Check bottom dock scratchpad chips first (not affected by viewport scroll)
    if (layout.dock_rect.contains(px, py)) {
        for (auto it = layout.scratchpad_chips.rbegin(); it != layout.scratchpad_chips.rend(); ++it) {
            if (it->rect.contains(px, py)) return &(*it);
        }
        return nullptr;
    }

    if (!layout.viewport_rect.contains(px, py)) {
        return nullptr;
    }

    double cy = py + scroll_y;
    for (auto wit = layout.workspaces.rbegin(); wit != layout.workspaces.rend(); ++wit) {
        for (auto tit = wit->tiles.rbegin(); tit != wit->tiles.rend(); ++tit) {
            if (tit->rect.contains(px, cy)) {
                return &(*tit);
            }
        }
        for (auto git = wit->groups.rbegin(); git != wit->groups.rend(); ++git) {
            for (auto tit = git->tab_tiles.rbegin(); tit != git->tab_tiles.rend(); ++tit) {
                if (tit->rect.contains(px, cy)) {
                    return &(*tit);
                }
            }
        }
    }
    return nullptr;
}

const ContainerGroupBox* hit_test_container_group(const LayoutResult& layout,
                                                  double px,
                                                  double py,
                                                  double scroll_y) {
    if (!layout.viewport_rect.contains(px, py)) {
        return nullptr;
    }
    double cy = py + scroll_y;
    for (auto wit = layout.workspaces.rbegin(); wit != layout.workspaces.rend(); ++wit) {
        for (auto git = wit->groups.rbegin(); git != wit->groups.rend(); ++git) {
            if (git->bounds.contains(px, cy)) {
                return &(*git);
            }
        }
    }
    return nullptr;
}

bool hit_test_close_btn(const TileBox& tile, double px, double py, double scroll_y) {
    double cy = tile.is_scratchpad_chip ? py : (py + scroll_y);
    return tile.close_btn_rect.contains(px, cy);
}

const WorkspaceBox* hit_test_workspace(const LayoutResult& layout,
                                       double px,
                                       double py,
                                       double scroll_y) {
    if (!layout.viewport_rect.contains(px, py)) return nullptr;
    double cy = py + scroll_y;
    for (const auto& wb : layout.workspaces) {
        if (wb.card_rect.contains(px, cy)) {
            return &wb;
        }
    }
    return nullptr;
}

const WorkspaceBox* hit_test_workspace_header(const LayoutResult& layout,
                                              double px,
                                              double py,
                                              double scroll_y) {
    if (!layout.viewport_rect.contains(px, py)) return nullptr;
    double cy = py + scroll_y;
    for (const auto& wb : layout.workspaces) {
        if (wb.header_rect.contains(px, cy)) {
            return &wb;
        }
    }
    return nullptr;
}

}  // namespace i3tv
