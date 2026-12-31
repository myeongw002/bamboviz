#pragma once

#include <cstdint>
#include <string>

namespace bamboviz {

enum class UiScalePreset : uint8_t {
    Auto = 0,
    Pct100 = 1,
    Pct125 = 2,
    Pct150 = 3,
    Pct175 = 4,
    Pct200 = 5,
    Pct250 = 6,
};

[[nodiscard]] const char* to_string(UiScalePreset preset);
[[nodiscard]] float preset_to_factor(UiScalePreset preset);
[[nodiscard]] UiScalePreset factor_to_preset(float factor);

// Persistent user preferences (~/.config/bamboviz/config.json).
struct AppConfig {
    UiScalePreset ui_scale_preset = UiScalePreset::Auto;
    float custom_ui_scale = 0.0f; // > 0 overrides preset
    float sidebar_width_base = 400.0f;
    bool vsync = false;
    int fps_limit = 0; // 0 = unlimited
};

[[nodiscard]] AppConfig load_app_config();
void save_app_config(const AppConfig& cfg);

struct DisplayScaleInfo {
    float os_scale = 1.0f;
    float physical_dpi = 96.0f;
    uint32_t primary_width = 1920;
    uint32_t primary_height = 1080;
    float recommended_auto_scale = 1.0f;
    std::string display_server = "X11";
};

[[nodiscard]] DisplayScaleInfo detect_display_scale(float bamboo_scale);

// All UI dimensions derived from a single global scale factor.
// Strictly independent of 3D point size and 3D viewport pixel resolution.
struct UiTheme {
    float scale = 1.5f;

    // Typography tokens (base logical px * scale)
    [[nodiscard]] float title_size() const { return 24.0f * scale; }
    [[nodiscard]] float section_size() const { return 20.0f * scale; }
    [[nodiscard]] float main_size() const { return 17.0f * scale; }
    [[nodiscard]] float button_size() const { return 17.0f * scale; }
    [[nodiscard]] float label_size() const { return 16.0f * scale; }
    [[nodiscard]] float stats_size() const { return 16.0f * scale; }
    [[nodiscard]] float desc_size() const { return 15.0f * scale; }
    [[nodiscard]] float min_size() const { return 14.0f * scale; }

    // Layout tokens
    [[nodiscard]] float sidebar_min_w() const { return 340.0f * scale; }
    [[nodiscard]] float sidebar_max_w() const { return 620.0f * scale; }
    [[nodiscard]] float sidebar_default_w() const { return 400.0f * scale; }
    [[nodiscard]] float pad_sm() const { return 6.0f * scale; }
    [[nodiscard]] float pad_md() const { return 10.0f * scale; }
    [[nodiscard]] float pad_lg() const { return 14.0f * scale; }
    [[nodiscard]] float gap_sm() const { return 5.0f * scale; }
    [[nodiscard]] float gap_md() const { return 8.0f * scale; }
    [[nodiscard]] float gap_lg() const { return 12.0f * scale; }
    [[nodiscard]] float radius_sm() const { return 5.0f * scale; }
    [[nodiscard]] float radius_md() const { return 7.0f * scale; }
    [[nodiscard]] float button_min_h() const { return 36.0f * scale; }
    [[nodiscard]] float handle_w() const { return 6.0f * scale; }
};

} // namespace bamboviz
