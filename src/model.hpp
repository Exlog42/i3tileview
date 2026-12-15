#pragma once

#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace i3tv {

struct Rect {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;

    bool contains(double px, double py) const {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

enum class ContainerKind {
    Normal,
    Tabbed,
    Stacked,
};

struct WindowInfo {
    int64_t con_id = 0;
    uint32_t xid = 0;
    std::string title;
    std::string wm_class;
    std::string wm_instance;
    std::string workspace_name;
    int workspace_num = -1;
    std::string output_name;
    bool focused = false;
    bool urgent = false;
    bool floating = false;
    bool sticky = false;
    bool fullscreen = false;
    bool in_scratchpad = false;
    bool actually_visible = false;
    ContainerKind container_kind = ContainerKind::Normal;
    int64_t group_id = 0;
    int64_t parent_con_id = 0;
    int group_index = 0;
    int group_size = 1;
    bool group_active = true;
    Rect raw_rect;
    Rect norm_rect;
    Rect group_norm_rect;
};

struct WorkspaceInfo {
    std::string name;
    int num = -1;
    std::string output;
    bool focused = false;
    bool visible = false;
    bool urgent = false;
    int64_t focused_con_id = 0;
    Rect rect;
    std::vector<WindowInfo> tiled_windows;
    std::vector<WindowInfo> floating_windows;
};

struct OutputInfo {
    std::string name;
    bool active = false;
    bool primary = false;
    std::string current_workspace;
    Rect rect;
};

struct DesktopSnapshot {
    std::vector<OutputInfo> outputs;
    std::vector<WorkspaceInfo> workspaces;
    std::vector<WindowInfo> scratchpad_windows;
    std::string focused_output;
    Rect focused_output_rect;
    int next_free_ws_num = 1;

    int total_window_count() const;
};

DesktopSnapshot parse_i3_snapshot(const nlohmann::json& tree,
                                    const nlohmann::json& workspaces_json,
                                    const nlohmann::json& outputs_json,
                                    uint32_t exclude_xid = 0);

bool matches_filter(const WindowInfo& w, const std::string& query);
std::string escape_i3_arg(const std::string& s);

}  // namespace i3tv
