#pragma once

#include "capture.hpp"
#include "config.hpp"
#include "layout.hpp"

#include <cairo/cairo.h>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace i3tv {

enum class DropKind {
    Idle,
    MoveWorkspace,
    MoveScratchpad,
    MoveNewWorkspace,
};

enum class DropEdge {
    Unset,
    IntoGroup,
    Left,
    Right,
    Top,
    Bottom,
};

enum class MenuAction {
    Noop,
    Focus,
    ToggleFloating,
    ToggleSticky,
    ToggleFullscreen,
    ToggleScratchpad,
    MoveWorkspace,
    MoveNewWorkspace,
    CloseWindow,
};

struct MenuItemHit {
    MenuAction action = MenuAction::Noop;
    std::string workspace_arg;
    Rect rect;
    std::string label;
    bool danger = false;
    bool active = false;
};

struct ContextMenuState {
    bool open = false;
    double x = 0.0;
    double y = 0.0;
    Rect bounds;
    WindowInfo target;
    int hovered_index = -1;
    std::vector<MenuItemHit> items;
};

struct RenderState {
    double scroll_y = 0.0;
    int64_t hovered_con_id = 0;
    int64_t hovered_tab_con_id = 0;
    int64_t hovered_group_id = 0;
    bool hovered_close = false;
    bool hovered_preview_close = false;
    std::string hovered_ws_name;
    bool hovered_new_ws = false;
    bool hovered_scratchpad = false;
    bool hovered_mode_topology = false;
    bool hovered_mode_grid = false;

    std::unordered_map<int64_t, int64_t> preview_tab_by_group;

    int64_t selected_con_id = 0;
    std::string filter_query;

    bool dragging = false;
    WindowInfo drag_win;
    Rect drag_source_rect;
    double drag_cursor_x = 0.0;
    double drag_cursor_y = 0.0;
    DropKind drop_kind = DropKind::Idle;
    std::string drop_ws_name;
    int64_t drop_target_con_id = 0;
    int64_t drop_group_id = 0;
    bool drop_reorder_tab = false;
    DropEdge drop_edge = DropEdge::Unset;

    ContextMenuState menu;
};

const TileBox* resolve_group_displayed_tab(const ContainerGroupBox& group,
                                           const RenderState& state);

void build_context_menu(ContextMenuState& menu,
                        const DesktopSnapshot& snap,
                        const WindowInfo& target,
                        double click_x,
                        double click_y,
                        double screen_w,
                        double screen_h,
                        double ui_scale);

void render_overview(cairo_t* cr,
                     const Config& cfg,
                     const DesktopSnapshot& snap,
                     const LayoutResult& layout,
                     const RenderState& state,
                     WindowCaptureCache& cache);

}  // namespace i3tv
