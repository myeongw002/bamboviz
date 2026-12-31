#include <bamboviz/ui/ui_theme.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#ifdef __linux__
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

namespace bamboviz {

const char* to_string(UiScalePreset preset) {
    switch (preset) {
        case UiScalePreset::Auto: return "Auto";
        case UiScalePreset::Pct100: return "100%";
        case UiScalePreset::Pct125: return "125%";
        case UiScalePreset::Pct150: return "150%";
        case UiScalePreset::Pct175: return "175%";
        case UiScalePreset::Pct200: return "200%";
        case UiScalePreset::Pct250: return "250%";
    }
    return "Auto";
}

float preset_to_factor(UiScalePreset preset) {
    switch (preset) {
        case UiScalePreset::Pct100: return 1.0f;
        case UiScalePreset::Pct125: return 1.25f;
        case UiScalePreset::Pct150: return 1.5f;
        case UiScalePreset::Pct175: return 1.75f;
        case UiScalePreset::Pct200: return 2.0f;
        case UiScalePreset::Pct250: return 2.5f;
        case UiScalePreset::Auto:
        default: return 1.5f;
    }
}

UiScalePreset factor_to_preset(float factor) {
    if (std::fabs(factor - 1.0f) < 0.05f) return UiScalePreset::Pct100;
    if (std::fabs(factor - 1.25f) < 0.05f) return UiScalePreset::Pct125;
    if (std::fabs(factor - 1.5f) < 0.05f) return UiScalePreset::Pct150;
    if (std::fabs(factor - 1.75f) < 0.05f) return UiScalePreset::Pct175;
    if (std::fabs(factor - 2.0f) < 0.05f) return UiScalePreset::Pct200;
    if (std::fabs(factor - 2.5f) < 0.05f) return UiScalePreset::Pct250;
    return UiScalePreset::Auto;
}

namespace {
fs::path config_path() {
    const char* home = std::getenv("HOME");
    if (!home) return fs::path(".bamboviz_config.json");
    return fs::path(home) / ".config" / "bamboviz" / "config.json";
}

std::string run_cmd(const char* cmd) {
    std::string out;
    FILE* p = popen(cmd, "r");
    if (!p) return out;
    char buf[256];
    while (fgets(buf, sizeof(buf), p)) out += buf;
    pclose(p);
    return out;
}
} // namespace

AppConfig load_app_config() {
    AppConfig cfg;
    std::ifstream in(config_path());
    if (!in) return cfg;
    std::string line;
    while (std::getline(in, line)) {
        if (line.find("\"ui_scale_preset\"") != std::string::npos) {
            auto colon = line.find(':');
            if (colon != std::string::npos) {
                int v = std::atoi(line.substr(colon + 1).c_str());
                if (v >= 0 && v <= 6) cfg.ui_scale_preset = static_cast<UiScalePreset>(v);
            }
        } else if (line.find("\"custom_ui_scale\"") != std::string::npos) {
            auto colon = line.find(':');
            if (colon != std::string::npos) {
                float v = std::strtof(line.substr(colon + 1).c_str(), nullptr);
                if (std::isfinite(v) && v >= 0.0f && v <= 3.0f) cfg.custom_ui_scale = v;
            }
        } else if (line.find("\"sidebar_width_base\"") != std::string::npos) {
            auto colon = line.find(':');
            if (colon != std::string::npos) {
                float v = std::strtof(line.substr(colon + 1).c_str(), nullptr);
                if (std::isfinite(v) && v >= 260.0f && v <= 600.0f) cfg.sidebar_width_base = v;
            }
        } else if (line.find("\"vsync\"") != std::string::npos) {
            cfg.vsync = (line.find("true") != std::string::npos);
        }
    }
    return cfg;
}

void save_app_config(const AppConfig& cfg) {
    const fs::path p = config_path();
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p);
    if (!out) return;
    out << "{\n"
        << "  \"ui_scale_preset\": " << int(cfg.ui_scale_preset) << ",\n"
        << "  \"custom_ui_scale\": " << cfg.custom_ui_scale << ",\n"
        << "  \"sidebar_width_base\": " << cfg.sidebar_width_base << ",\n"
        << "  \"vsync\": " << (cfg.vsync ? "true" : "false") << "\n"
        << "}\n";
}

DisplayScaleInfo detect_display_scale(float bamboo_scale) {
    DisplayScaleInfo info;
    info.os_scale = (bamboo_scale > 0.1f) ? bamboo_scale : 1.0f;

    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    info.display_server = (wayland && wayland[0] != '\0') ? "Wayland" : "X11";

    if (info.display_server == "X11") {
        // Fast Xlib query via dlopen (avoids ~130 ms popen("xrandr") subprocess overhead).
        bool got_x = false;
#ifdef __linux__
        using XOpenDisplayFn = void* (*)(const char*);
        using XCloseDisplayFn = int (*)(void*);
        using XDisplayWidthFn = int (*)(void*, int);
        using XDisplayHeightFn = int (*)(void*, int);
        using XDisplayWidthMMFn = int (*)(void*, int);
        using XDisplayHeightMMFn = int (*)(void*, int);
        using XDefaultScreenFn = int (*)(void*);
        if (void* lib = dlopen("libX11.so.6", RTLD_LAZY)) {
            auto fn_open = reinterpret_cast<XOpenDisplayFn>(dlsym(lib, "XOpenDisplay"));
            auto fn_close = reinterpret_cast<XCloseDisplayFn>(dlsym(lib, "XCloseDisplay"));
            auto fn_w = reinterpret_cast<XDisplayWidthFn>(dlsym(lib, "XDisplayWidth"));
            auto fn_h = reinterpret_cast<XDisplayHeightFn>(dlsym(lib, "XDisplayHeight"));
            auto fn_wmm = reinterpret_cast<XDisplayWidthMMFn>(dlsym(lib, "XDisplayWidthMM"));
            auto fn_hmm = reinterpret_cast<XDisplayHeightMMFn>(dlsym(lib, "XDisplayHeightMM"));
            auto fn_scr = reinterpret_cast<XDefaultScreenFn>(dlsym(lib, "XDefaultScreen"));
            if (fn_open && fn_close && fn_w && fn_h && fn_wmm && fn_hmm && fn_scr) {
                if (void* dpy = fn_open(nullptr)) {
                    const int s = fn_scr(dpy);
                    const int w = fn_w(dpy, s);
                    const int h = fn_h(dpy, s);
                    const int mm_w = fn_wmm(dpy, s);
                    const int mm_h = fn_hmm(dpy, s);
                    fn_close(dpy);
                    if (w > 0 && h > 0) {
                        info.primary_width = uint32_t(w);
                        info.primary_height = uint32_t(h);
                        if (mm_w > 0 && mm_h > 0) {
                            const float dpi_x = float(w) / (float(mm_w) / 25.4f);
                            const float dpi_y = float(h) / (float(mm_h) / 25.4f);
                            info.physical_dpi = 0.5f * (dpi_x + dpi_y);
                        }
                        got_x = true;
                    }
                }
            }
        }
#endif
        if (!got_x) {
            const std::string xr = run_cmd("xrandr --query 2>/dev/null | grep ' connected primary' | head -n 1");
            if (!xr.empty()) {
                uint32_t w = 0, h = 0, mm_w = 0, mm_h = 0;
                auto pos = xr.find("primary ");
                if (pos != std::string::npos) std::sscanf(xr.c_str() + pos + 8, "%ux%u", &w, &h);
                auto mm_pos = xr.find("mm x ");
                if (mm_pos != std::string::npos) {
                    size_t start = mm_pos;
                    while (start > 0 && xr[start - 1] >= '0' && xr[start - 1] <= '9') --start;
                    mm_w = uint32_t(std::atoi(xr.c_str() + start));
                    mm_h = uint32_t(std::atoi(xr.c_str() + mm_pos + 5));
                }
                if (w > 0 && h > 0) {
                    info.primary_width = w;
                    info.primary_height = h;
                    if (mm_w > 0 && mm_h > 0) {
                        const float dpi_x = float(w) / (float(mm_w) / 25.4f);
                        const float dpi_y = float(h) / (float(mm_h) / 25.4f);
                        info.physical_dpi = 0.5f * (dpi_x + dpi_y);
                    }
                }
            }
        }
    }

    // Avoid double-scaling if BamboUI already applies OS fractional scale (>1.05).
    if (info.os_scale > 1.05f) {
        info.recommended_auto_scale = 1.0f;
    } else if (info.primary_width >= 3840 || info.physical_dpi >= 180.0f) {
        info.recommended_auto_scale = 1.5f;
    } else if (info.primary_width >= 2560 || info.physical_dpi >= 130.0f) {
        info.recommended_auto_scale = 1.25f;
    } else {
        info.recommended_auto_scale = 1.0f;
    }
    return info;
}

} // namespace bamboviz
