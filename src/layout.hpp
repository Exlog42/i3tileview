#pragma once

#include "model.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace i3tv {

enum class ViewMode {
    Topology,
    Grid,
};

struct TileBox {
    WindowInfo win;
    Rect rect;            // Screen-space (adjusted by scroll_y when hit-testing/drawing)
    Rect close_btn_rect;  // Top-right close button inside rect
    bool is_scratchpad_chip = false;
    bool is_tab_item = false;
};

struct ContainerGroupBox {
    int64_t group_id = 0;
    ContainerKind kind = ContainerKind::Tabbed;
    Rect bounds;
    Rect tab_bar_rect;
    Rect preview_rect;
    Rect preview_close_btn_rect;
    std::vector<TileBox> tab_tiles;
};

struct WorkspaceBox {
    WorkspaceInfo ws;
    Rect card_rect;
    Rect header_rect;
    Rect canvas_rect;
    std::vector<TileBox> tiles;
    std::vector<ContainerGroupBox> groups;
};

struct LayoutResult {
    ViewMode mode = ViewMode::Topology;
    double width = 0.0;
    double height = 0.0;
    double ui_scale = 1.0;

    Rect header_rect;
    Rect mode_topology_rect;
    Rect mode_grid_rect;

    Rect viewport_rect;
    double content_height = 0.0;
    double max_scroll = 0.0;

    Rect dock_rect;
    Rect scratchpad_zone_rect;
    Rect new_ws_zone_rect;

    std::vector<WorkspaceBox> workspaces;
    std::vector<TileBox> scratchpad_chips;
    std::vector<const TileBox*> all_tiles;  // Ordered pointers into workspaces & scratchpad
};

LayoutResult compute_layout(const DesktopSnapshot& snap,
                            ViewMode mode,
                            double width,
                            double height,
                            double dpi);

// Hit-testing helpers take viewport pointer coordinates (px, py) and current scroll_y.
const TileBox* hit_test_tile(const LayoutResult& layout, double px, double py, double scroll_y);
const ContainerGroupBox* hit_test_container_group(const LayoutResult& layout,
                                                  double px,
                                                  double py,
                                                  double scroll_y);
bool hit_test_close_btn(const TileBox& tile, double px, double py, double scroll_y);
const WorkspaceBox* hit_test_workspace(const LayoutResult& layout,
                                       double px,
                                       double py,
                                       double scroll_y);
const WorkspaceBox* hit_test_workspace_header(const LayoutResult& layout,
                                              double px,
                                              double py,
                                              double scroll_y);

}  // namespace i3tv
