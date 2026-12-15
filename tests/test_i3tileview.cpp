#include "config.hpp"
#include "layout.hpp"
#include "model.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace {

bool approx(double a, double b, double eps = 1e-4) {
    return std::abs(a - b) <= eps;
}

void test_config_and_colors() {
    i3tv::Color c;
    assert(i3tv::parse_hex_color("#4C7899", c));
    assert(approx(c.r, 0x4C / 255.0));
    assert(approx(c.g, 0x78 / 255.0));
    assert(approx(c.b, 0x99 / 255.0));
    assert(approx(c.a, 1.0));

    assert(i3tv::parse_hex_color("#101216E0", c));
    assert(approx(c.a, 0xE0 / 255.0));
    assert(!i3tv::parse_hex_color("#12345", c));

    const char* tmp_cfg = "/tmp/i3tileview_test_cfg.ini";
    {
        std::ofstream out(tmp_cfg);
        out << "[appearance]\n"
            << "border_focused = #8ABEB7\n"
            << "corner_radius = 4\n"
            << "font_family = JetBrains Mono\n"
            << "[layout]\n"
            << "default_mode = grid\n"
            << "[capture]\n"
            << "thumb_max_size = 384\n"
            << "enable_thumbnails = false\n";
    }
    i3tv::Config cfg = i3tv::load_config(tmp_cfg);
    assert(approx(cfg.border_focused.r, 0x8A / 255.0));
    assert(approx(cfg.corner_radius, 4.0));
    assert(cfg.font_family == "JetBrains Mono");
    assert(cfg.default_mode == "grid");
    assert(cfg.thumb_max_size == 384);
    assert(cfg.enable_thumbnails == false);
    std::remove(tmp_cfg);
}

void test_i3_snapshot_parsing_and_subdivision() {
    json outputs = json::array({
        {{"name", "eDP-1"}, {"active", true}, {"primary", true},
         {"current_workspace", "1"},
         {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1200}}}},
        {{"name", "DP-2"}, {"active", true}, {"primary", false},
         {"current_workspace", "3"},
         {"rect", {{"x", 1920}, {"y", 0}, {"width", 1440}, {"height", 2560}}}},
    });

    json workspaces = json::array({
        {{"num", 1}, {"name", "1"}, {"output", "eDP-1"}, {"focused", true}, {"visible", true}, {"urgent", false},
         {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1170}}}},
        {{"num", 3}, {"name", "3"}, {"output", "DP-2"}, {"focused", false}, {"visible", true}, {"urgent", true},
         {"rect", {{"x", 1920}, {"y", 0}, {"width", 1440}, {"height", 2560}}}},
    });

    json tree = {
        {"type", "root"},
        {"nodes", json::array({
            {
                {"type", "output"}, {"name", "__i3"},
                {"nodes", json::array({
                    {
                        {"type", "workspace"}, {"name", "__i3_scratch"},
                        {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1200}}},
                        {"floating_nodes", json::array({
                            {
                                {"id", 9001}, {"window", 0}, {"type", "floating_con"},
                                {"nodes", json::array({
                                    {{"id", 9002}, {"window", 7777}, {"name", "Scratch Term"},
                                     {"window_properties", {{"class", "kitty"}, {"instance", "kitty"}}},
                                     {"rect", {{"x", 100}, {"y", 100}, {"width", 800}, {"height", 500}}}}
                                })}
                            }
                        })}
                    }
                })}
            },
            {
                {"type", "output"}, {"name", "eDP-1"},
                {"nodes", json::array({
                    {{"type", "con"}, {"name", "content"},
                     {"nodes", json::array({
                         {
                             {"type", "workspace"}, {"name", "1"}, {"num", 1},
                             {"focus", json::array({102, 101})},
                             {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1170}}},
                             {"nodes", json::array({
                                 // Left half: single tiled terminal
                                 {{"id", 101}, {"window", 1001}, {"name", "vim main.cpp"},
                                  {"focused", true},
                                  {"window_properties", {{"class", "kitty"}, {"instance", "kitty"}}},
                                  {"rect", {{"x", 0}, {"y", 0}, {"width", 960}, {"height", 1170}}}},
                                 // Right half: tabbed container with 2 windows (explicit null fields as i3 sends)
                                 {{"id", 102}, {"window", nullptr}, {"name", nullptr}, {"layout", "tabbed"},
                                  {"focus", json::array({103, 104})},
                                  {"rect", {{"x", 960}, {"y", 0}, {"width", 960}, {"height", 1170}}},
                                  {"nodes", json::array({
                                      {{"id", 103}, {"window", 1002}, {"name", "Firefox"},
                                       {"window_properties", {{"class", "firefox"}, {"instance", "Navigator"}}},
                                       {"rect", {{"x", 960}, {"y", 30}, {"width", 960}, {"height", 1140}}}},
                                      {{"id", 104}, {"window", 1003}, {"name", "Docs"},
                                       {"window_properties", {{"class", "firefox"}, {"instance", "Navigator"}}},
                                       {"rect", {{"x", 960}, {"y", 30}, {"width", 960}, {"height", 1140}}}}
                                  })}}
                             })},
                             {"floating_nodes", json::array({
                                 {{"id", 105}, {"window", 0}, {"type", "floating_con"},
                                  {"nodes", json::array({
                                      {{"id", 106}, {"window", 1004}, {"name", "Volume Control"},
                                       {"sticky", true},
                                       {"window_properties", {{"class", "Pavucontrol"}, {"instance", "pavucontrol"}}},
                                       {"rect", {{"x", 400}, {"y", 300}, {"width", 600}, {"height", 400}}}},
                                      // Own overlay window must be excluded
                                      {{"id", 107}, {"window", 8888}, {"name", "i3tileview"},
                                       {"window_properties", {{"class", "i3tileview"}, {"instance", "i3tileview"}}},
                                       {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1200}}}}
                                  })}}
                             })}
                         }
                     })}}
                })}
            },
            {
                {"type", "output"}, {"name", "DP-2"},
                {"nodes", json::array({
                    {{"type", "con"}, {"name", "content"},
                     {"nodes", json::array({
                         {
                             {"type", "workspace"}, {"name", "3"}, {"num", 3},
                             {"focus", json::array({201})},
                             {"rect", {{"x", 1920}, {"y", 0}, {"width", 1440}, {"height", 2560}}},
                             {"nodes", json::array({
                                 // Stacked container with 2 windows
                                 {{"id", 201}, {"window", 0}, {"layout", "stacked"},
                                  {"focus", json::array({202, 203})},
                                  {"rect", {{"x", 1920}, {"y", 0}, {"width", 1440}, {"height", 2560}}},
                                  {"nodes", json::array({
                                      {{"id", 202}, {"window", 2001}, {"name", "Top Stack"},
                                       {"window_properties", {{"class", "Code"}, {"instance", "code"}}},
                                       {"rect", {{"x", 1920}, {"y", 40}, {"width", 1440}, {"height", 2520}}}},
                                      {{"id", 203}, {"window", 2002}, {"name", "Bottom Stack"},
                                       {"window_properties", {{"class", "Code"}, {"instance", "code"}}},
                                       {"rect", {{"x", 1920}, {"y", 40}, {"width", 1440}, {"height", 2520}}}}
                                  })}}
                             })}
                         }
                     })}}
                })}
            }
        })}
    };

    i3tv::DesktopSnapshot snap = i3tv::parse_i3_snapshot(tree, workspaces, outputs, 8888);

    assert(snap.outputs.size() == 2);
    assert(snap.focused_output == "eDP-1");
    assert(snap.next_free_ws_num == 2);  // 1 and 3 exist, so 2 is next free
    assert(snap.workspaces.size() == 2);
    assert(snap.scratchpad_windows.size() == 1);
    assert(snap.scratchpad_windows[0].xid == 7777);
    assert(snap.scratchpad_windows[0].in_scratchpad);

    // Workspace 1: 3 tiled (1 + 2 subdivided tabs) + 1 floating (excluded 8888)
    const auto& ws1 = snap.workspaces[0];
    assert(ws1.num == 1);
    assert(ws1.focused_con_id == 103);
    assert(ws1.tiled_windows.size() == 3);
    assert(ws1.floating_windows.size() == 1);
    assert(ws1.floating_windows[0].sticky);

    // Tabbed group keeps true right-half container bounds [0.5..1.0] and groups tabs by container id
    assert(approx(ws1.tiled_windows[0].norm_rect.x, 0.0));
    assert(approx(ws1.tiled_windows[0].norm_rect.w, 0.5));
    assert(ws1.tiled_windows[0].group_id == 0);
    assert(ws1.tiled_windows[0].actually_visible == true);
    assert(ws1.tiled_windows[1].container_kind == i3tv::ContainerKind::Tabbed);
    assert(ws1.tiled_windows[1].group_id == 102);
    assert(ws1.tiled_windows[1].parent_con_id == 102);
    assert(ws1.tiled_windows[1].group_index == 0);
    assert(ws1.tiled_windows[1].group_size == 2);
    assert(ws1.tiled_windows[1].group_active == true);
    assert(approx(ws1.tiled_windows[1].group_norm_rect.x, 0.5));
    assert(approx(ws1.tiled_windows[1].group_norm_rect.w, 0.5));
    assert(ws1.tiled_windows[1].actually_visible == true);   // active tab 103
    assert(ws1.tiled_windows[2].container_kind == i3tv::ContainerKind::Tabbed);
    assert(ws1.tiled_windows[2].group_id == 102);
    assert(ws1.tiled_windows[2].group_index == 1);
    assert(ws1.tiled_windows[2].group_active == false);
    assert(approx(ws1.tiled_windows[2].group_norm_rect.x, 0.5));
    assert(approx(ws1.tiled_windows[2].group_norm_rect.w, 0.5));
    assert(ws1.tiled_windows[2].actually_visible == false);  // occluded tab 104

    // Workspace 3: stacked container groups both windows under container 201
    const auto& ws3 = snap.workspaces[1];
    assert(ws3.num == 3);
    assert(ws3.focused_con_id == 202);
    assert(ws3.tiled_windows.size() == 2);
    assert(ws3.tiled_windows[0].container_kind == i3tv::ContainerKind::Stacked);
    assert(ws3.tiled_windows[0].group_id == 201);
    assert(ws3.tiled_windows[0].group_index == 0);
    assert(ws3.tiled_windows[0].group_active == true);   // active stack 202
    assert(ws3.tiled_windows[0].actually_visible == true);
    assert(ws3.tiled_windows[1].group_id == 201);
    assert(ws3.tiled_windows[1].group_index == 1);
    assert(ws3.tiled_windows[1].group_active == false);  // occluded stack 203
    assert(ws3.tiled_windows[1].actually_visible == false);
    assert(snap.scratchpad_windows[0].actually_visible == false);

    // Total window count: 3 + 1 + 2 + 1 scratchpad = 7
    assert(snap.total_window_count() == 7);

    // Filter & escape helpers
    assert(i3tv::matches_filter(ws1.tiled_windows[1], "fire"));
    assert(i3tv::matches_filter(ws1.tiled_windows[1], "navigator"));
    assert(!i3tv::matches_filter(ws1.tiled_windows[1], "kitty"));
    assert(i3tv::escape_i3_arg(R"(1: "code" \ dev)") == R"(1: \"code\" \\ dev)");

    // Layout & hit-testing at 144 DPI (1.5x scale)
    auto topo = i3tv::compute_layout(snap, i3tv::ViewMode::Topology, 1920, 1200, 144.0);
    assert(approx(topo.ui_scale, 1.5));
    assert(topo.workspaces.size() == 2);
    assert(topo.workspaces[0].groups.size() == 1);
    assert(topo.workspaces[0].groups[0].kind == i3tv::ContainerKind::Tabbed);
    assert(topo.workspaces[0].groups[0].tab_tiles.size() == 2);
    assert(topo.workspaces[1].groups.size() == 1);
    assert(topo.workspaces[1].groups[0].kind == i3tv::ContainerKind::Stacked);
    assert(topo.workspaces[1].groups[0].tab_tiles.size() == 2);
    assert(topo.scratchpad_chips.size() == 1);
    assert(topo.all_tiles.size() == 7);

    // Hit-test first tile center
    const auto& first_tile = topo.workspaces[0].tiles[0];
    double hx = first_tile.rect.x + first_tile.rect.w * 0.5;
    double hy = first_tile.rect.y + first_tile.rect.h * 0.5;
    const i3tv::TileBox* hit = i3tv::hit_test_tile(topo, hx, hy, 0.0);
    assert(hit && hit->win.con_id == first_tile.win.con_id);

    // Hit-test tab pill and container group preview area
    const auto& grp = topo.workspaces[0].groups[0];
    const auto& second_tab = grp.tab_tiles[1];
    const i3tv::TileBox* tab_hit = i3tv::hit_test_tile(
        topo, second_tab.rect.x + second_tab.rect.w * 0.5,
        second_tab.rect.y + second_tab.rect.h * 0.5, 0.0);
    assert(tab_hit && tab_hit->is_tab_item && tab_hit->win.con_id == 104);
    const i3tv::ContainerGroupBox* grp_hit = i3tv::hit_test_container_group(
        topo, grp.preview_rect.x + grp.preview_rect.w * 0.5,
        grp.preview_rect.y + grp.preview_rect.h * 0.5, 0.0);
    assert(grp_hit && grp_hit->group_id == 102);

    // Hit-test close button
    double cx = first_tile.close_btn_rect.x + first_tile.close_btn_rect.w * 0.5;
    double cy = first_tile.close_btn_rect.y + first_tile.close_btn_rect.h * 0.5;
    assert(i3tv::hit_test_close_btn(first_tile, cx, cy, 0.0));

    // Grid mode
    auto grid = i3tv::compute_layout(snap, i3tv::ViewMode::Grid, 1920, 1200, 144.0);
    assert(grid.all_tiles.size() == 7);
    // Ensure grid tiles do not overlap
    for (size_t i = 0; i < grid.workspaces[0].tiles.size(); ++i) {
        const auto& a = grid.workspaces[0].tiles[i].rect;
        for (size_t j = i + 1; j < grid.workspaces[0].tiles.size(); ++j) {
            const auto& b = grid.workspaces[0].tiles[j].rect;
            bool overlap_x = (a.x < b.x + b.w) && (a.x + a.w > b.x);
            bool overlap_y = (a.y < b.y + b.h) && (a.y + a.h > b.y);
            assert(!(overlap_x && overlap_y));
        }
    }
}

void test_hidden_workspace_layout_synthesis() {
    json outputs = json::array({
        {{"name", "eDP-1"}, {"active", true}, {"primary", true},
         {"current_workspace", "1"},
         {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1200}}}}
    });
    json workspaces = json::array({
        {{"num", 1}, {"name", "1"}, {"output", "eDP-1"}, {"focused", true}, {"visible", true},
         {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1170}}}},
        {{"num", 4}, {"name", "4"}, {"output", "eDP-1"}, {"focused", false}, {"visible", false},
         {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1170}}}}
    });
    // Simulate moving a window into hidden workspace 4: both children still report stale full-screen rect
    json tree = {
        {"type", "root"},
        {"nodes", json::array({
            {
                {"type", "output"}, {"name", "eDP-1"},
                {"nodes", json::array({
                    {{"type", "con"}, {"name", "content"},
                     {"nodes", json::array({
                         {{"type", "workspace"}, {"name", "1"}, {"num", 1},
                          {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1170}}},
                          {"nodes", json::array({
                              {{"id", 10}, {"window", 110}, {"name", "Term"},
                               {"focused", true},
                               {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1170}}}}
                          })}},
                         {{"type", "workspace"}, {"name", "4"}, {"num", 4}, {"layout", "splith"},
                          {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1170}}},
                          {"nodes", json::array({
                              {{"id", 41}, {"window", 410}, {"name", "Left"}, {"percent", 0.5},
                               {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1170}}}},
                              {{"id", 42}, {"window", 0}, {"layout", "splitv"}, {"percent", 0.5},
                               {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1170}}},
                               {"nodes", json::array({
                                   {{"id", 43}, {"window", 430}, {"name", "TopRight"}, {"percent", 0.25},
                                    {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1170}}}},
                                   {{"id", 44}, {"window", 440}, {"name", "BotRight"}, {"percent", 0.75},
                                    {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1170}}}}
                               })}}
                          })}}
                     })}}
                })}
            }
        })}
    };

    i3tv::DesktopSnapshot snap = i3tv::parse_i3_snapshot(tree, workspaces, outputs, 0);
    assert(snap.workspaces.size() == 2);
    const auto& ws4 = snap.workspaces[1];
    assert(!ws4.visible);
    assert(ws4.tiled_windows.size() == 3);
    // Left: [0..0.5], full height
    assert(approx(ws4.tiled_windows[0].norm_rect.x, 0.0));
    assert(approx(ws4.tiled_windows[0].norm_rect.w, 0.5));
    assert(approx(ws4.tiled_windows[0].norm_rect.h, 1.0));
    // TopRight: [0.5..1.0], top 25%
    assert(approx(ws4.tiled_windows[1].norm_rect.x, 0.5));
    assert(approx(ws4.tiled_windows[1].norm_rect.w, 0.5));
    assert(approx(ws4.tiled_windows[1].norm_rect.y, 0.0));
    assert(approx(ws4.tiled_windows[1].norm_rect.h, 0.25));
    // BotRight: [0.5..1.0], bottom 75%
    assert(approx(ws4.tiled_windows[2].norm_rect.x, 0.5));
    assert(approx(ws4.tiled_windows[2].norm_rect.w, 0.5));
    assert(approx(ws4.tiled_windows[2].norm_rect.y, 0.25));
    assert(approx(ws4.tiled_windows[2].norm_rect.h, 0.75));
}

}  // namespace

int main() {
    test_config_and_colors();
    test_i3_snapshot_parsing_and_subdivision();
    test_hidden_workspace_layout_synthesis();
    std::printf("All i3tileview unit tests passed.\n");
    return 0;
}
