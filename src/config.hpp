#pragma once

#include <string>

namespace i3tv {

struct Color {
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    double a = 1.0;
};

bool parse_hex_color(const std::string& hex, Color& out);

struct Config {
    // [appearance]
    Color backdrop{0x10 / 255.0, 0x12 / 255.0, 0x16 / 255.0, 0xE0 / 255.0};
    Color header_bg{0x17 / 255.0, 0x19 / 255.0, 0x1D / 255.0, 0xF2 / 255.0};
    Color card_bg{0x1D / 255.0, 0x20 / 255.0, 0x25 / 255.0, 1.0};
    Color card_bg_focused{0x21 / 255.0, 0x26 / 255.0, 0x2E / 255.0, 1.0};
    Color tile_bg{0x17 / 255.0, 0x19 / 255.0, 0x1E / 255.0, 1.0};
    Color border{0x32 / 255.0, 0x36 / 255.0, 0x3F / 255.0, 1.0};
    Color border_focused{0x4C / 255.0, 0x78 / 255.0, 0x99 / 255.0, 1.0};
    Color accent_hover{0x8A / 255.0, 0xBE / 255.0, 0xB7 / 255.0, 1.0};
    Color accent_urgent{0xF0 / 255.0, 0xC6 / 255.0, 0x74 / 255.0, 1.0};
    Color accent_danger{0xA5 / 255.0, 0x42 / 255.0, 0x42 / 255.0, 1.0};
    Color badge_active_bg{0x28 / 255.0, 0x55 / 255.0, 0x77 / 255.0, 1.0};
    Color text_primary{0xE6 / 255.0, 0xE8 / 255.0, 0xEA / 255.0, 1.0};
    Color text_secondary{0x9A / 255.0, 0xA1 / 255.0, 0xA8 / 255.0, 1.0};
    Color text_muted{0x6B / 255.0, 0x73 / 255.0, 0x7D / 255.0, 1.0};

    std::string font_family = "LXGW WenKai";
    std::string mono_font_family = "monospace";
    double corner_radius = 0.0;

    // [layout]
    std::string default_mode = "topology";

    // [capture]
    int thumb_max_size = 512;
    int refresh_interval_sec = 3;
    bool enable_thumbnails = true;
};

std::string default_config_path();
Config load_config(const std::string& path = "");

}  // namespace i3tv
