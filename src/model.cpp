#include "model.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <unordered_map>

namespace i3tv {
namespace {

uint32_t json_u32(const nlohmann::json& j, const char* key, uint32_t fallback = 0) {
    auto it = j.find(key);
    if (it != j.end() && it->is_number()) return it->get<uint32_t>();
    return fallback;
}

int64_t json_i64(const nlohmann::json& j, const char* key, int64_t fallback = 0) {
    auto it = j.find(key);
    if (it != j.end() && it->is_number()) return it->get<int64_t>();
    return fallback;
}

int json_i32(const nlohmann::json& j, const char* key, int fallback = -1) {
    auto it = j.find(key);
    if (it != j.end() && it->is_number()) return it->get<int>();
    return fallback;
}

double json_double(const nlohmann::json& j, const char* key, double fallback = 0.0) {
    auto it = j.find(key);
    if (it != j.end() && it->is_number()) return it->get<double>();
    return fallback;
}

bool json_bool(const nlohmann::json& j, const char* key, bool fallback = false) {
    auto it = j.find(key);
    if (it != j.end() && it->is_boolean()) return it->get<bool>();
    return fallback;
}

std::string json_str(const nlohmann::json& j, const char* key, const std::string& fallback = "") {
    auto it = j.find(key);
    if (it != j.end() && it->is_string()) return it->get<std::string>();
    return fallback;
}

Rect parse_rect(const nlohmann::json& j) {
    if (!j.is_object()) return {};
    Rect r;
    r.x = json_double(j, "x", 0.0);
    r.y = json_double(j, "y", 0.0);
    r.w = json_double(j, "width", 0.0);
    r.h = json_double(j, "height", 0.0);
    return r;
}

bool is_excluded_window(const nlohmann::json& node, uint32_t exclude_xid) {
    uint32_t xid = json_u32(node, "window", 0u);
    if (xid == 0) return true;
    if (exclude_xid != 0 && xid == exclude_xid) return true;

    if (node.contains("window_properties") && node["window_properties"].is_object()) {
        std::string cls = json_str(node["window_properties"], "class");
        if (cls == "i3tileview") return true;
    }
    return false;
}

struct GroupMeta {
    int64_t group_id = 0;
    int64_t parent_con_id = 0;
    ContainerKind kind = ContainerKind::Normal;
    int index = 0;
    int size = 1;
    bool active = true;
    Rect container_rect{};
};

Rect normalize_rect(const Rect& r, const Rect& ws_rect) {
    if (ws_rect.w <= 1.0 || ws_rect.h <= 1.0) {
        return {0.0, 0.0, 1.0, 1.0};
    }
    double nx = std::clamp((r.x - ws_rect.x) / ws_rect.w, 0.0, 1.0);
    double ny = std::clamp((r.y - ws_rect.y) / ws_rect.h, 0.0, 1.0);
    double nw = std::clamp(r.w / ws_rect.w, 0.01, 1.0 - nx);
    double nh = std::clamp(r.h / ws_rect.h, 0.01, 1.0 - ny);
    return {nx, ny, nw, nh};
}

WindowInfo make_window_info(const nlohmann::json& node,
                            const std::string& ws_name,
                            int ws_num,
                            const std::string& output_name,
                            bool is_floating,
                            bool is_scratchpad,
                            bool is_actually_visible,
                            const GroupMeta& group,
                            const Rect& effective_rect,
                            const Rect& ws_rect) {
    WindowInfo w;
    w.con_id = json_i64(node, "id", 0);
    w.xid = json_u32(node, "window", 0u);
    w.title = json_str(node, "name");
    if (node.contains("window_properties") && node["window_properties"].is_object()) {
        const auto& props = node["window_properties"];
        w.wm_class = json_str(props, "class");
        w.wm_instance = json_str(props, "instance");
        if (w.title.empty()) {
            w.title = json_str(props, "title");
        }
    }
    if (w.title.empty()) {
        w.title = !w.wm_class.empty() ? w.wm_class : "(untitled)";
    }

    w.workspace_name = ws_name;
    w.workspace_num = ws_num;
    w.output_name = output_name;
    w.focused = json_bool(node, "focused", false);
    w.urgent = json_bool(node, "urgent", false);
    w.floating = is_floating;
    w.sticky = json_bool(node, "sticky", false);
    w.fullscreen = json_i32(node, "fullscreen_mode", 0) != 0;
    w.in_scratchpad = is_scratchpad;
    w.actually_visible = is_actually_visible;
    w.container_kind = group.kind;
    w.group_id = group.group_id;
    w.parent_con_id = group.parent_con_id;
    w.group_index = group.index;
    w.group_size = group.size;
    w.group_active = group.active;
    w.raw_rect = effective_rect;
    w.norm_rect = normalize_rect(effective_rect, ws_rect);
    if (group.group_id != 0 && group.container_rect.w > 1.0 && group.container_rect.h > 1.0) {
        w.group_norm_rect = normalize_rect(group.container_rect, ws_rect);
    } else {
        w.group_norm_rect = w.norm_rect;
    }
    return w;
}

int64_t get_top_focus_id(const nlohmann::json& node) {
    auto it = node.find("focus");
    if (it != node.end() && it->is_array() && !it->empty() && (*it)[0].is_number()) {
        return (*it)[0].get<int64_t>();
    }
    return 0;
}

void collect_tiled_nodes(const nlohmann::json& node,
                         const WorkspaceInfo& ws,
                         const GroupMeta& group,
                         bool is_exposed,
                         bool has_forced_rect,
                         const Rect& forced_rect,
                         uint32_t exclude_xid,
                         std::vector<WindowInfo>& out);

// Distribute `container_rect` across `node["nodes"]` according to `layout` and `percent`.
// Tabbed/stacked containers pass their full container bounds to each tab and attach GroupMeta,
// while hidden workspaces synthesize clean split rects from `layout` + `percent`.
void collect_container_children(const nlohmann::json& node,
                                const WorkspaceInfo& ws,
                                const GroupMeta& group,
                                bool is_exposed,
                                bool has_forced_rect,
                                const Rect& container_rect,
                                uint32_t exclude_xid,
                                std::vector<WindowInfo>& out) {
    const auto children_it = node.find("nodes");
    if (children_it == node.end() || !children_it->is_array() || children_it->empty()) {
        return;
    }
    const auto& children = *children_it;
    size_t n = children.size();
    std::string layout = json_str(node, "layout");
    Rect node_rect = parse_rect(node.value("rect", nlohmann::json::object()));

    Rect base = container_rect;
    if (base.w <= 1.0 || base.h <= 1.0) {
        base = (node_rect.w > 1.0 && node_rect.h > 1.0) ? node_rect : ws.rect;
    }

    if (layout == "tabbed" || layout == "stacked") {
        GroupMeta child_group;
        child_group.group_id = json_i64(node, "id", 0);
        child_group.parent_con_id = child_group.group_id;
        child_group.kind = (layout == "tabbed") ? ContainerKind::Tabbed : ContainerKind::Stacked;
        child_group.size = static_cast<int>(n);
        child_group.container_rect = base;

        int64_t top_id = get_top_focus_id(node);
        bool matched_top = false;
        if (top_id != 0) {
            for (const auto& ch : children) {
                if (json_i64(ch, "id", 0) == top_id) {
                    matched_top = true;
                    break;
                }
            }
        }
        for (size_t i = 0; i < n; ++i) {
            child_group.index = static_cast<int>(i);
            child_group.active =
                matched_top ? (json_i64(children[i], "id", 0) == top_id) : (i == 0);
            bool child_exposed = is_exposed && child_group.active;
            collect_tiled_nodes(children[i], ws, child_group, child_exposed,
                                true, base, exclude_xid, out);
        }
        return;
    }

    // Hidden workspaces in i3 retain stale child rects until focused/rendered; synthesize
    // clean slices from container layout + child percent weights whenever !ws.visible.
    GroupMeta child_meta = group;
    child_meta.parent_con_id = json_i64(node, "id", 0);

    if (!ws.visible || (has_forced_rect && (node_rect.w <= 1.0 || node_rect.h <= 1.0))) {
        std::vector<double> weights(n, 0.0);
        double sum = 0.0;
        for (size_t i = 0; i < n; ++i) {
            double pct = json_double(children[i], "percent", 0.0);
            weights[i] = (pct > 0.001) ? pct : (1.0 / static_cast<double>(n));
            sum += weights[i];
        }
        if (sum <= 0.0) {
            sum = static_cast<double>(n);
            std::fill(weights.begin(), weights.end(), 1.0);
        }

        bool vertical = (layout == "splitv");
        double cursor = vertical ? base.y : base.x;
        for (size_t i = 0; i < n; ++i) {
            double frac = weights[i] / sum;
            Rect slice = base;
            if (vertical) {
                slice.y = cursor;
                slice.h = base.h * frac;
                cursor += slice.h;
            } else {
                slice.x = cursor;
                slice.w = base.w * frac;
                cursor += slice.w;
            }
            collect_tiled_nodes(children[i], ws, child_meta, is_exposed, true, slice, exclude_xid, out);
        }
        return;
    }

    // Visible workspace normal split container: preserve i3-rendered split rects
    // (or map proportionally when inside a tabbed/stacked forced slice).
    for (size_t i = 0; i < n; ++i) {
        const auto& child = children[i];
        if (has_forced_rect && node_rect.w > 1.0 && node_rect.h > 1.0) {
            Rect cr = parse_rect(child.value("rect", nlohmann::json::object()));
            Rect mapped;
            mapped.x = base.x + ((cr.x - node_rect.x) / node_rect.w) * base.w;
            mapped.y = base.y + ((cr.y - node_rect.y) / node_rect.h) * base.h;
            mapped.w = (cr.w / node_rect.w) * base.w;
            mapped.h = (cr.h / node_rect.h) * base.h;
            collect_tiled_nodes(child, ws, child_meta, is_exposed, true, mapped, exclude_xid, out);
        } else {
            collect_tiled_nodes(child, ws, child_meta, is_exposed, false, Rect{}, exclude_xid, out);
        }
    }
}

void collect_tiled_nodes(const nlohmann::json& node,
                         const WorkspaceInfo& ws,
                         const GroupMeta& group,
                         bool is_exposed,
                         bool has_forced_rect,
                         const Rect& forced_rect,
                         uint32_t exclude_xid,
                         std::vector<WindowInfo>& out) {
    if (!node.is_object()) return;

    Rect node_rect = parse_rect(node.value("rect", nlohmann::json::object()));
    Rect effective_rect = has_forced_rect ? forced_rect : node_rect;

    uint32_t win_id = json_u32(node, "window", 0u);
    const auto children_it = node.find("nodes");
    bool has_children = (children_it != node.end() && children_it->is_array() && !children_it->empty());

    if (win_id != 0 && !has_children) {
        if (!is_excluded_window(node, exclude_xid)) {
            out.push_back(make_window_info(node, ws.name, ws.num, ws.output,
                                           false, false, is_exposed, group,
                                           effective_rect, ws.rect));
        }
        return;
    }

    if (!has_children) {
        return;
    }

    collect_container_children(node, ws, group, is_exposed, has_forced_rect,
                               effective_rect, exclude_xid, out);
}

void collect_floating_windows(const nlohmann::json& floating_nodes,
                              const std::string& ws_name,
                              int ws_num,
                              const std::string& output_name,
                              bool is_scratchpad,
                              bool is_actually_visible,
                              const Rect& ws_rect,
                              uint32_t exclude_xid,
                              std::vector<WindowInfo>& out) {
    if (!floating_nodes.is_array()) return;
    for (const auto& fnode : floating_nodes) {
        if (!fnode.is_object()) continue;

        uint32_t win_id = json_u32(fnode, "window", 0u);
        if (win_id != 0) {
            if (!is_excluded_window(fnode, exclude_xid)) {
                Rect r = parse_rect(fnode.value("rect", nlohmann::json::object()));
                out.push_back(make_window_info(fnode, ws_name, ws_num, output_name,
                                               true, is_scratchpad, is_actually_visible,
                                               GroupMeta{}, r, ws_rect));
            }
        }
        if (fnode.contains("nodes") && fnode["nodes"].is_array()) {
            // Walk inner nodes inside a floating container
            for (const auto& inner : fnode["nodes"]) {
                if (json_u32(inner, "window", 0u) != 0 && !is_excluded_window(inner, exclude_xid)) {
                    Rect r = parse_rect(inner.value("rect", nlohmann::json::object()));
                    out.push_back(make_window_info(inner, ws_name, ws_num, output_name,
                                                   true, is_scratchpad, is_actually_visible,
                                                   GroupMeta{}, r, ws_rect));
                } else if (inner.contains("nodes")) {
                    collect_floating_windows(inner["nodes"], ws_name, ws_num, output_name,
                                             is_scratchpad, is_actually_visible, ws_rect,
                                             exclude_xid, out);
                }
            }
        }
    }
}

void find_workspaces_in_tree(const nlohmann::json& node,
                             const std::string& current_output,
                             std::vector<std::pair<std::string, const nlohmann::json*>>& out_ws,
                             const nlohmann::json*& out_scratchpad) {
    if (!node.is_object()) return;
    std::string type = json_str(node, "type");
    std::string name = json_str(node, "name");

    if (type == "output") {
        if (name == "__i3") {
            // Check inside __i3 for __i3_scratch
            if (node.contains("nodes") && node["nodes"].is_array()) {
                for (const auto& child : node["nodes"]) {
                    find_workspaces_in_tree(child, name, out_ws, out_scratchpad);
                }
            }
            return;
        }
        if (node.contains("nodes") && node["nodes"].is_array()) {
            for (const auto& child : node["nodes"]) {
                find_workspaces_in_tree(child, name, out_ws, out_scratchpad);
            }
        }
        return;
    }

    if (type == "workspace") {
        if (name == "__i3_scratch") {
            out_scratchpad = &node;
        } else {
            out_ws.emplace_back(current_output, &node);
        }
        return;
    }

    if (node.contains("nodes") && node["nodes"].is_array()) {
        for (const auto& child : node["nodes"]) {
            find_workspaces_in_tree(child, current_output, out_ws, out_scratchpad);
        }
    }
}

std::string to_lower_str(const std::string& s) {
    std::string r = s;
    std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return r;
}

}  // namespace

int DesktopSnapshot::total_window_count() const {
    int count = static_cast<int>(scratchpad_windows.size());
    for (const auto& ws : workspaces) {
        count += static_cast<int>(ws.tiled_windows.size() + ws.floating_windows.size());
    }
    return count;
}

DesktopSnapshot parse_i3_snapshot(const nlohmann::json& tree,
                                    const nlohmann::json& workspaces_json,
                                    const nlohmann::json& outputs_json,
                                    uint32_t exclude_xid) {
    DesktopSnapshot snap;

    // 1. Parse outputs
    if (outputs_json.is_array()) {
        for (const auto& o : outputs_json) {
            if (!o.is_object()) continue;
            OutputInfo info;
            info.name = json_str(o, "name");
            info.active = json_bool(o, "active", false);
            info.primary = json_bool(o, "primary", false);
            info.current_workspace = json_str(o, "current_workspace");
            if (o.contains("rect") && o["rect"].is_object()) {
                info.rect = parse_rect(o["rect"]);
            }
            if (info.active && info.rect.w > 0 && info.rect.h > 0) {
                snap.outputs.push_back(info);
            }
        }
    }

    // 2. Index workspace metadata from GET_WORKSPACES
    struct WsMeta {
        int num = -1;
        std::string output;
        bool focused = false;
        bool visible = false;
        bool urgent = false;
        Rect rect;
    };
    std::unordered_map<std::string, WsMeta> ws_meta_map;
    std::set<int> used_ws_nums;

    if (workspaces_json.is_array()) {
        for (const auto& wj : workspaces_json) {
            if (!wj.is_object()) continue;
            std::string name = json_str(wj, "name");
            WsMeta m;
            m.num = json_i32(wj, "num", -1);
            m.output = json_str(wj, "output");
            m.focused = json_bool(wj, "focused", false);
            m.visible = json_bool(wj, "visible", false);
            m.urgent = json_bool(wj, "urgent", false);
            if (wj.contains("rect") && wj["rect"].is_object()) {
                m.rect = parse_rect(wj["rect"]);
            }
            if (!name.empty()) {
                ws_meta_map[name] = m;
            }
            if (m.num > 0) {
                used_ws_nums.insert(m.num);
            }
            if (m.focused) {
                snap.focused_output = m.output;
            }
        }
    }

    int candidate = 1;
    while (used_ws_nums.count(candidate)) {
        ++candidate;
    }
    snap.next_free_ws_num = candidate;

    // Resolve focused_output_rect
    for (const auto& o : snap.outputs) {
        if (!snap.focused_output.empty() && o.name == snap.focused_output) {
            snap.focused_output_rect = o.rect;
            break;
        }
    }
    if (snap.focused_output_rect.w <= 0 && !snap.outputs.empty()) {
        for (const auto& o : snap.outputs) {
            if (o.primary) {
                snap.focused_output = o.name;
                snap.focused_output_rect = o.rect;
                break;
            }
        }
        if (snap.focused_output_rect.w <= 0) {
            snap.focused_output = snap.outputs[0].name;
            snap.focused_output_rect = snap.outputs[0].rect;
        }
    }

    // 3. Traverse GET_TREE
    std::vector<std::pair<std::string, const nlohmann::json*>> ws_nodes;
    const nlohmann::json* scratch_node = nullptr;
    find_workspaces_in_tree(tree, "", ws_nodes, scratch_node);

    for (const auto& [out_name, ws_ptr] : ws_nodes) {
        const auto& wj = *ws_ptr;
        WorkspaceInfo ws;
        ws.name = json_str(wj, "name");
        ws.num = json_i32(wj, "num", -1);
        ws.output = out_name;
        ws.focused = json_bool(wj, "focused", false);
        ws.urgent = json_bool(wj, "urgent", false);
        if (wj.contains("rect") && wj["rect"].is_object()) {
            ws.rect = parse_rect(wj["rect"]);
        }

        auto meta_it = ws_meta_map.find(ws.name);
        if (meta_it != ws_meta_map.end()) {
            ws.num = meta_it->second.num;
            if (ws.output.empty()) ws.output = meta_it->second.output;
            ws.focused = ws.focused || meta_it->second.focused;
            ws.visible = meta_it->second.visible;
            ws.urgent = ws.urgent || meta_it->second.urgent;
            if (ws.rect.w <= 0 || ws.rect.h <= 0) {
                ws.rect = meta_it->second.rect;
            }
        }
        if (ws.focused) {
            ws.visible = true;
        }
        if (ws.rect.w <= 1.0 || ws.rect.h <= 1.0) {
            for (const auto& o : snap.outputs) {
                if (o.name == ws.output && o.rect.w > 1.0 && o.rect.h > 1.0) {
                    ws.rect = o.rect;
                    break;
                }
            }
            if (ws.rect.w <= 1.0 || ws.rect.h <= 1.0) {
                ws.rect = snap.focused_output_rect;
            }
        }

        collect_container_children(wj, ws, GroupMeta{}, ws.visible, false,
                                   ws.rect, exclude_xid, ws.tiled_windows);
        // Walk workspace focus chain to find the leaf tiled window where new windows would open
        {
            const nlohmann::json* cur = &wj;
            for (int depth = 0; depth < 32 && cur && cur->is_object(); ++depth) {
                uint32_t win_id = json_u32(*cur, "window", 0u);
                const auto ch_it = cur->find("nodes");
                bool has_ch = (ch_it != cur->end() && ch_it->is_array() && !ch_it->empty());
                if (win_id != 0 && !has_ch) {
                    if (!is_excluded_window(*cur, exclude_xid)) {
                        ws.focused_con_id = json_i64(*cur, "id", 0);
                    }
                    break;
                }
                if (!has_ch) break;
                int64_t top = get_top_focus_id(*cur);
                const nlohmann::json* next = nullptr;
                if (top != 0) {
                    for (const auto& ch : *ch_it) {
                        if (json_i64(ch, "id", 0) == top) {
                            next = &ch;
                            break;
                        }
                    }
                }
                if (!next) next = &((*ch_it)[0]);
                cur = next;
            }
            if (ws.focused_con_id == 0 && !ws.tiled_windows.empty()) {
                ws.focused_con_id = ws.tiled_windows.back().con_id;
            }
        }
        if (wj.contains("floating_nodes")) {
            collect_floating_windows(wj["floating_nodes"], ws.name, ws.num, ws.output,
                                     false, ws.visible, ws.rect, exclude_xid,
                                     ws.floating_windows);
        }

        // Propagate child focus/urgency to workspace and enforce fullscreen occlusion
        bool has_fullscreen = false;
        for (const auto& w : ws.tiled_windows) {
            if (w.focused) ws.focused = true;
            if (w.urgent) ws.urgent = true;
            if (w.fullscreen) has_fullscreen = true;
        }
        for (const auto& w : ws.floating_windows) {
            if (w.focused) ws.focused = true;
            if (w.urgent) ws.urgent = true;
            if (w.fullscreen) has_fullscreen = true;
        }
        if (has_fullscreen && ws.visible) {
            for (auto& w : ws.tiled_windows) {
                w.actually_visible = w.fullscreen;
            }
            for (auto& w : ws.floating_windows) {
                w.actually_visible = w.fullscreen;
            }
        }

        snap.workspaces.push_back(std::move(ws));
    }

    // Sort workspaces by num (>0 first), then name
    std::sort(snap.workspaces.begin(), snap.workspaces.end(),
              [](const WorkspaceInfo& a, const WorkspaceInfo& b) {
                  bool a_num = a.num > 0;
                  bool b_num = b.num > 0;
                  if (a_num != b_num) return a_num;
                  if (a_num && a.num != b.num) return a.num < b.num;
                  return a.name < b.name;
              });

    // 4. Scratchpad windows
    if (scratch_node && scratch_node->contains("floating_nodes")) {
        Rect scratch_rect = parse_rect(scratch_node->value("rect", nlohmann::json::object()));
        if (scratch_rect.w <= 0) {
            scratch_rect = snap.focused_output_rect;
        }
        collect_floating_windows((*scratch_node)["floating_nodes"], "__i3_scratch", -1,
                                 snap.focused_output, true, false, scratch_rect, exclude_xid,
                                 snap.scratchpad_windows);
    }

    return snap;
}

bool matches_filter(const WindowInfo& w, const std::string& query) {
    if (query.empty()) return true;
    std::string q = to_lower_str(query);
    if (to_lower_str(w.title).find(q) != std::string::npos) return true;
    if (to_lower_str(w.wm_class).find(q) != std::string::npos) return true;
    if (to_lower_str(w.wm_instance).find(q) != std::string::npos) return true;
    if (to_lower_str(w.workspace_name).find(q) != std::string::npos) return true;
    return false;
}

std::string escape_i3_arg(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '\\' || c == '"') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    return out;
}

}  // namespace i3tv
