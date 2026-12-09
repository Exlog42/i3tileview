#include "config.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace i3tv {
namespace {

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

bool parse_byte(const char* p, double& out) {
    int hi = hex_val(p[0]);
    int lo = hex_val(p[1]);
    if (hi < 0 || lo < 0) return false;
    out = static_cast<double>((hi << 4) | lo) / 255.0;
    return true;
}

bool parse_bool(const std::string& val, bool fallback) {
    std::string v = to_lower(trim(val));
    if (v == "true" || v == "1" || v == "yes" || v == "on") return true;
    if (v == "false" || v == "0" || v == "no" || v == "off") return false;
    return fallback;
}

}  // namespace

bool parse_hex_color(const std::string& hex, Color& out) {
    std::string s = trim(hex);
    if (!s.empty() && s[0] == '#') {
        s = s.substr(1);
    }
    if (s.size() != 6 && s.size() != 8) {
        return false;
    }
    Color c;
    if (!parse_byte(&s[0], c.r) || !parse_byte(&s[2], c.g) || !parse_byte(&s[4], c.b)) {
        return false;
    }
    if (s.size() == 8) {
        if (!parse_byte(&s[6], c.a)) return false;
    } else {
        c.a = 1.0;
    }
    out = c;
    return true;
}

std::string default_config_path() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) {
        return std::string(xdg) + "/i3tileview/config.ini";
    }
    const char* home = std::getenv("HOME");
    if (home && *home) {
        return std::string(home) + "/.config/i3tileview/config.ini";
    }
    return "";
}

Config load_config(const std::string& path) {
    Config cfg;
    std::string target = path.empty() ? default_config_path() : path;
    if (target.empty()) {
        return cfg;
    }

    std::ifstream in(target);
    if (!in.is_open()) {
        return cfg;
    }

    std::string section;
    std::string line;
    while (std::getline(in, line)) {
        // Strip inline comments only outside values or at '#' / ';' when leading
        std::string trimmed = trim(line);
        if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';') {
            continue;
        }
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            section = to_lower(trim(trimmed.substr(1, trimmed.size() - 2)));
            continue;
        }
        size_t eq = trimmed.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string key = to_lower(trim(trimmed.substr(0, eq)));
        std::string val = trim(trimmed.substr(eq + 1));

        // Strip optional quotes
        if (val.size() >= 2 &&
            ((val.front() == '"' && val.back() == '"') ||
             (val.front() == '\'' && val.back() == '\''))) {
            val = val.substr(1, val.size() - 2);
        }

        if (section == "appearance") {
            if (key == "backdrop") parse_hex_color(val, cfg.backdrop);
            else if (key == "header_bg") parse_hex_color(val, cfg.header_bg);
            else if (key == "card_bg") parse_hex_color(val, cfg.card_bg);
            else if (key == "card_bg_focused") parse_hex_color(val, cfg.card_bg_focused);
            else if (key == "tile_bg") parse_hex_color(val, cfg.tile_bg);
            else if (key == "border") parse_hex_color(val, cfg.border);
            else if (key == "border_focused") parse_hex_color(val, cfg.border_focused);
            else if (key == "accent_hover") parse_hex_color(val, cfg.accent_hover);
            else if (key == "accent_urgent") parse_hex_color(val, cfg.accent_urgent);
            else if (key == "accent_danger") parse_hex_color(val, cfg.accent_danger);
            else if (key == "badge_active_bg") parse_hex_color(val, cfg.badge_active_bg);
            else if (key == "text_primary") parse_hex_color(val, cfg.text_primary);
            else if (key == "text_secondary") parse_hex_color(val, cfg.text_secondary);
            else if (key == "text_muted") parse_hex_color(val, cfg.text_muted);
            else if (key == "font_family" && !val.empty()) cfg.font_family = val;
            else if (key == "mono_font_family" && !val.empty()) cfg.mono_font_family = val;
            else if (key == "corner_radius") {
                try {
                    cfg.corner_radius = std::clamp(std::stod(val), 0.0, 24.0);
                } catch (...) {
                }
            }
        } else if (section == "layout") {
            if (key == "default_mode") {
                std::string m = to_lower(val);
                if (m == "topology" || m == "grid") {
                    cfg.default_mode = m;
                }
            }
        } else if (section == "capture") {
            if (key == "thumb_max_size") {
                try {
                    cfg.thumb_max_size = std::clamp(std::stoi(val), 128, 1024);
                } catch (...) {
                }
            } else if (key == "refresh_interval_sec") {
                try {
                    cfg.refresh_interval_sec = std::clamp(std::stoi(val), 1, 60);
                } catch (...) {
                }
            } else if (key == "enable_thumbnails") {
                cfg.enable_thumbnails = parse_bool(val, cfg.enable_thumbnails);
            }
        }
    }

    return cfg;
}

}  // namespace i3tv
