#pragma once
// UI appearance themes for Luminous Rabbit (PSP 480x272 & host).
// Smooth late-2000s anime VN / lolita summer elegance. Zero copyrighted assets bundled.

#include "soft_ui.hpp"

#include <SDL2/SDL.h>

#include <cstdint>
#include <string>
#include <vector>

namespace lr {

using UiColor = Rgba;

enum class ThemeId {
    NightRabbit = 0, // Twilight Haruka
    SoraSky8Bit = 1, // Sora Summer
};

struct StarPoint {
    float x, y, phase, speed;
    std::uint8_t size;
};

struct UiTheme {
    ThemeId id;
    const char *name;
    const char *short_desc;
    bool light_ui;

    UiColor bg_top;
    UiColor bg_bottom;
    UiColor title_text;
    UiColor title_shadow;
    UiColor text;
    UiColor muted;
    UiColor accent;
    UiColor lavender;
    UiColor gold;
    UiColor mint;
    UiColor warn;
    UiColor warn_bg;

    UiColor panel_bg;
    UiColor panel_inner;
    UiColor panel_shadow;
    UiColor btn_bg;
    UiColor btn_sel_bg;
    UiColor btn_stripe_idle;
    UiColor btn_border_idle;
    UiColor list_sel_bg;
    UiColor divider;
    UiColor pearl;
    UiColor preview_bg;
    UiColor footer_bg;
    UiColor footer_text;
    UiColor footer_ver;
    UiColor logo_card_bg;
    UiColor logo_card_border;
    UiColor ribbon_wing;
    UiColor ribbon_center;
};

enum class BoxColorId {
    ThemeAuto = 0,
    IvoryLace = 1,
    Midnight = 2,
    SakuraRose = 3,
    Hydrangea = 4,
    SkyGlass = 5,
    BlackRibbon = 6,
    Count = 7,
};

enum class BoxSizeId {
    Compact = 0,
    Normal = 1,
    Large = 2,
    Count = 3,
};

enum class BoxStyleId {
    Luminous = 0, // Soft lace/bow card matching the active theme
    Original = 1, // Classic PC frosted sky-blue strip + outlined white text
    Count = 2,
};

enum class DisplayFontId {
    OpenSans = 0,
    VeraSerif = 1,
    SoftLight = 2,
    SoftItalic = 3,
    Count = 4,
};

struct TextBoxPrefs {
    int opacity_pct{85}; // 25, 45, 65, 85, 100
    BoxColorId color{BoxColorId::ThemeAuto};
    BoxSizeId size{BoxSizeId::Normal};
    BoxStyleId style{BoxStyleId::Original};

    // Classic VN config options
    bool screen_effects{true}; // enables BG crossfades, sprite fade-ins, and @Flash
    int effects_speed{3};      // 1 (slow) .. 5 (fast), default 3 (1.0x)
    int text_speed{4};         // 1 (slow) .. 5 (instant), default 4 (fast)
    int auto_speed{0};         // 0 (off), 1 (slow) .. 4 (fast)
    bool auto_wait_voice{true}; // Wait for voice line to finish before Auto advances
    DisplayFontId display_font{DisplayFontId::VeraSerif};
    bool color_text{true};      // subtle per-character dialogue tinting
    bool skip_read_only{false}; // Allow skipping unread lines out of the box (configurable)
    bool voice_sync{true};      // Sync text reveal timing to actual voice line duration

    // Global GUI typography customization (applies across menus, museum, cards & dialogue)
    DisplayFontId gui_font{DisplayFontId::VeraSerif};
    int gui_font_scale{2}; // 0=Small (+0), 1=Normal (+1), 2=Large (+2 / x2), 3=X-Large (+3)
    bool gui_style_titles{false};
    bool hide_extras_notice{false}; // Suppress startup notice if voices/movies are missing
    bool show_quick_bar{false};      // Show compact button legend under the dialogue box
    bool show_status_pill{false};    // Show top-right scenario/Auto/Skip/Log pill

    // Independent volume mixer (0..100%)
    int vol_master{90};
    int vol_bgm{80};
    int vol_sfx{85};
    int vol_voice{95};
    bool music_player_pc{false}; // false=Luminous styled player, true=PC Remaster minimalist 3-column player
};

struct TextBoxPalette {
    UiColor bg;
    UiColor outer;
    UiColor inner;
    UiColor text;
    UiColor speaker_bg;
    UiColor speaker_text;
    UiColor accent;
    UiColor ribbon;
    bool dark_bg;
};

enum class PspBindId {
    Cross = 0,
    Circle = 1,
    Triangle = 2,
    Square = 3,
    LTrigger = 4,
    RTrigger = 5,
    Start = 6,
    Select = 7,
    Count = 8,
};

struct ControlsPrefs {
    PspBindId confirm{PspBindId::Cross};    // Advance / OK
    PspBindId cancel{PspBindId::Circle};    // Back / Menu
    PspBindId hide_ui{PspBindId::Triangle}; // Toggle dialogue box
    PspBindId backlog{PspBindId::Square};   // Open dialogue log
    PspBindId auto_mode{PspBindId::Start};  // Toggle Auto Mode in-game
    bool swap_lr{false};                    // Swap Prev/Next scene shoulders
};

const UiTheme &get_theme(ThemeId id);
ThemeId next_theme(ThemeId id);

const char *box_color_name(BoxColorId id);
const char *box_size_name(BoxSizeId id);
const char *display_font_name(DisplayFontId id);
FontKind display_font_kind(DisplayFontId id);
const char *gui_font_scale_name(int scale);
const char *psp_bind_name(PspBindId id);
const char *psp_bind_short(PspBindId id);
PspBindId step_psp_bind(PspBindId current, int delta);
void apply_controls_preset_jp(ControlsPrefs &ctrl, bool jp_style);
void reset_controls_defaults(ControlsPrefs &ctrl);
float effects_speed_mul(int level);
float text_speed_cps(int level);      // 0 = instant
float auto_mode_delay_sec(int level); // 0 = off
int step_box_opacity(int current, int delta);
BoxColorId step_box_color(BoxColorId current, int delta);
BoxSizeId step_box_size(BoxSizeId current, int delta);
const char *box_style_name(BoxStyleId id);
BoxStyleId step_box_style(BoxStyleId current, int delta);
DisplayFontId step_display_font(DisplayFontId current, int delta);
TextBoxPalette resolve_textbox_palette(const UiTheme &theme, const TextBoxPrefs &prefs);

void draw_theme_background(SDL_Renderer *r, const UiTheme &theme, const std::vector<StarPoint> &stars,
                           float time, bool animate);

void save_ui_prefs(const std::string &data_dir, ThemeId theme, bool animate_bg, bool clock_333,
                   const TextBoxPrefs &box, const ControlsPrefs &ctrl);
void load_ui_prefs(const std::string &data_dir, ThemeId &theme, bool &animate_bg, bool &clock_333,
                   TextBoxPrefs &box, ControlsPrefs &ctrl);

} // namespace lr
