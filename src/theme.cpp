#include "theme.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <string>

namespace lr {
namespace {

constexpr int kScreenW = 480;
constexpr int kScreenH = 272;

UiColor lerp_c(UiColor a, UiColor b, float t) {
    t = std::max(0.f, std::min(1.f, t));
    return {
        static_cast<std::uint8_t>(a.r + (b.r - a.r) * t),
        static_cast<std::uint8_t>(a.g + (b.g - a.g) * t),
        static_cast<std::uint8_t>(a.b + (b.b - a.b) * t),
        static_cast<std::uint8_t>(a.a + (b.a - a.a) * t),
    };
}

const UiTheme kTwilightLaceTheme{
    ThemeId::NightRabbit, "Miyuki Rose",       "Twilight rose & Aoi sky", false,
    {15, 9, 19, 255},                                                // deep twilight plum
    {42, 18, 40, 255},                                               // Miyuki rose dusk horizon
    {255, 240, 246, 255},                                            // luminous blossom ivory title
    {10, 6, 14, 210},     {254, 242, 248, 255},                      // crisp rose-ivory text
    {198, 212, 236, 255},                                            // soft Aoi sky muted
    {255, 92, 138, 255},                                             // Miyuki rose-magenta (#FF5C8A)
    {92, 200, 255, 255},                                             // Aoi sky-blue (#5CC8FF)
    {248, 198, 152, 255},                                            // warm sunset peach
    {146, 224, 208, 255},                                            // clear mint visited dot
    {255, 98, 118, 255},                                             // vivid crimson alert
    {52, 20, 42, 238},    {20, 11, 24, 244},                         // dark twilight-rose glass
    {255, 92, 138, 128},                                             // rose hairline border
    {10, 6, 14, 136},     {24, 13, 28, 240},    {78, 26, 52, 248},   // selected Miyuki rose button
    {255, 118, 158, 218}, {92, 200, 255, 178},  {48, 20, 40, 228},   {255, 92, 138, 130},
    {152, 216, 255, 192}, {14, 8, 18, 240},     {18, 10, 22, 226},   {254, 234, 242, 255},
    {158, 216, 252, 255}, {22, 12, 26, 236},                         // logo card backing
    {255, 92, 138, 212},                                             // logo card rose border
    {92, 200, 255, 226},                                             // Aoi sky ribbon
    {255, 244, 248, 255},                                            // pearl center
};

const UiTheme kSoraSummerTheme{
    ThemeId::SoraSky8Bit, "Clinical White",     "Sterile steel & glass", true,
    {212, 224, 236, 255}, {246, 250, 255, 255}, {255, 255, 255, 255},    {168, 192, 216, 255},
    {18, 28, 42, 255},    {62, 82, 108, 255},   {38, 106, 176, 255},     {172, 54, 68, 255},
    {184, 128, 48, 255},  {46, 152, 114, 255},  {206, 58, 78, 255},      {252, 254, 255, 246},
    {252, 254, 255, 246}, {132, 168, 208, 155}, {16, 14, 24, 96},        {252, 254, 255, 246},
    {44, 108, 178, 246},  {38, 106, 176, 255},  {132, 168, 208, 155},    {238, 244, 252, 255},
    {132, 168, 208, 155}, {38, 106, 176, 255},  {238, 244, 252, 255},    {168, 192, 216, 255},
    {252, 252, 255, 255}, {38, 106, 176, 255},  {252, 254, 255, 246},    {38, 106, 176, 255},
    {38, 106, 176, 255},  {255, 255, 255, 255},
};

void draw_soft_cloud(SDL_Renderer *r, int cx, int cy, int scale, float alpha_mul) {
    const std::uint8_t a_w = static_cast<std::uint8_t>(228 * alpha_mul);
    const std::uint8_t a_l = static_cast<std::uint8_t>(118 * alpha_mul);
    // Soft periwinkle-lavender cloud underside shadow
    ui_fill_circle(r, cx - scale, cy + scale / 3, scale * 7 / 10, {158, 166, 228, a_l});
    ui_fill_circle(r, cx, cy + scale / 2, scale * 4 / 5, {146, 156, 222, a_l});
    ui_fill_circle(r, cx + scale, cy + scale / 3, scale * 2 / 3, {158, 166, 228, a_l});
    // Fluffy pure-white sunlit cloud puffs
    ui_fill_circle(r, cx - scale, cy, scale * 3 / 4, {246, 250, 255, a_w});
    ui_fill_circle(r, cx - scale / 3, cy - scale / 3, scale, {255, 255, 255, a_w});
    ui_fill_circle(r, cx + scale / 2, cy - scale / 5, scale * 4 / 5, {252, 254, 255, a_w});
    ui_fill_circle(r, cx + scale + scale / 5, cy + scale / 8, scale * 3 / 5, {246, 250, 255, a_w});
}

void draw_sora_summer_sky(SDL_Renderer *r, float time, bool animate) {
    const UiTheme &th = kSoraSummerTheme;
    for (int y = 0; y < kScreenH; y += 2) {
        const float t = static_cast<float>(y) / static_cast<float>(kScreenH);
        ui_fill(r, 0, y, kScreenW, 2, lerp_c(th.bg_top, th.bg_bottom, t));
    }
    ui_fill_circle(r, 404, 52, 60, {38, 106, 176, 26});
    ui_fill_circle(r, 404, 52, 28, {38, 106, 176, 40});
    if (!animate)
        return;
    for (int i = 0; i < 16; ++i) {
        const float px = std::fmod(static_cast<float>(i * 67 + 19) + time * (3.2f + (i % 3) * 1.4f),
                                   static_cast<float>(kScreenW));
        const float py = std::fmod(static_cast<float>(i * 43 + 12) + std::sin(time * 1.2f + i) * 10.f,
                                   static_cast<float>(kScreenH - 28));
        const float pulse = 0.35f + 0.65f * (0.5f + 0.5f * std::sin(time * 2.1f + i * 1.3f));
        ui_fill_circle(r, static_cast<int>(px), static_cast<int>(py), (i % 3 == 0) ? 2 : 1,
                       {38, 106, 176, static_cast<std::uint8_t>(pulse * 145.f)});
    }
}

void draw_twilight_lace_sky(SDL_Renderer *r, const UiTheme &theme, const std::vector<StarPoint> &stars,
                            float time, bool animate) {
    for (int y = 0; y < kScreenH; y += 2) {
        const float t = static_cast<float>(y) / static_cast<float>(kScreenH);
        ui_fill(r, 0, y, kScreenW, 2, lerp_c(theme.bg_top, theme.bg_bottom, t));
    }
    // Soft Miyuki Rose atmospheric halo
    ui_fill_circle(r, 404, 52, 64, {124, 34, 78, 30});
    ui_fill_circle(r, 404, 52, 38, {92, 200, 255, 26});
    ui_fill_circle(r, 404, 52, 16, {255, 208, 228, 84});

    if (!animate)
        return;
    for (const StarPoint &s : stars) {
        const float pulse = 0.35f + 0.65f * (0.5f + 0.5f * std::sin(time * s.speed + s.phase));
        const std::uint8_t a = static_cast<std::uint8_t>(pulse * 185.f);
        ui_fill_circle(r, static_cast<int>(s.x), static_cast<int>(s.y), s.size, {255, 182, 212, a});
        if (s.size >= 2 && pulse > 0.72f) {
            ui_draw_diamond(r, static_cast<int>(s.x), static_cast<int>(s.y), 3,
                            {186, 228, 255, static_cast<std::uint8_t>(a / 2)});
        }
    }
}

} // namespace

const UiTheme &get_theme(ThemeId id) {
    return (id == ThemeId::SoraSky8Bit) ? kSoraSummerTheme : kTwilightLaceTheme;
}

ThemeId next_theme(ThemeId id) {
    return (id == ThemeId::NightRabbit) ? ThemeId::SoraSky8Bit : ThemeId::NightRabbit;
}

const char *box_color_name(BoxColorId id) {
    switch (id) {
    case BoxColorId::ThemeAuto:
        return "Match Theme";
    case BoxColorId::IvoryLace:
        return "Ivory Lace";
    case BoxColorId::Midnight:
        return "Miyuki Rose";
    case BoxColorId::SakuraRose:
        return "Sakura Rose";
    case BoxColorId::Hydrangea:
        return "Hydrangea";
    case BoxColorId::SkyGlass:
        return "Sky Glass";
    case BoxColorId::BlackRibbon:
        return "Black Ribbon";
    default:
        return "Match Theme";
    }
}

const char *box_size_name(BoxSizeId id) {
    switch (id) {
    case BoxSizeId::Compact:
        return "Compact";
    case BoxSizeId::Normal:
        return "Normal";
    case BoxSizeId::Large:
        return "Large";
    default:
        return "Normal";
    }
}

const char *box_style_name(BoxStyleId id) {
    return (id == BoxStyleId::Original) ? "PC Original" : "Luminous";
}

BoxStyleId step_box_style(BoxStyleId current, int delta) {
    const int n = static_cast<int>(BoxStyleId::Count);
    return static_cast<BoxStyleId>((static_cast<int>(current) + delta + n) % n);
}

const char *display_font_name(DisplayFontId id) {
    switch (id) {
    case DisplayFontId::OpenSans:
        return "Open Sans";
    case DisplayFontId::VeraSerif:
        return "Vera Serif";
    case DisplayFontId::SoftLight:
        return "Soft Light";
    case DisplayFontId::SoftItalic:
        return "Soft Italic";
    default:
        return "Open Sans";
    }
}

FontKind display_font_kind(DisplayFontId id) {
    switch (id) {
    case DisplayFontId::VeraSerif:
        return FontKind::Title;
    case DisplayFontId::SoftLight:
        return FontKind::Light;
    case DisplayFontId::SoftItalic:
        return FontKind::Italic;
    case DisplayFontId::OpenSans:
    default:
        return FontKind::Body;
    }
}

float effects_speed_mul(int level) {
    static const float kMul[] = {1.85f, 1.35f, 1.0f, 0.7f, 0.42f};
    const int idx = std::max(0, std::min(4, level - 1));
    return kMul[idx];
}

float text_speed_cps(int level) {
    static const float kCps[] = {18.f, 34.f, 58.f, 96.f, 0.f}; // 0 = instant
    const int idx = std::max(0, std::min(4, level - 1));
    return kCps[idx];
}

float auto_mode_delay_sec(int level) {
    static const float kSec[] = {0.f, 4.6f, 3.2f, 2.1f, 1.2f}; // 0 = off
    const int idx = std::max(0, std::min(4, level));
    return kSec[idx];
}

DisplayFontId step_display_font(DisplayFontId current, int delta) {
    const int n = static_cast<int>(DisplayFontId::Count);
    return static_cast<DisplayFontId>((static_cast<int>(current) + delta + n) % n);
}

const char *psp_bind_name(PspBindId id) {
    switch (id) {
    case PspBindId::Cross:
        return "Cross";
    case PspBindId::Circle:
        return "Circle";
    case PspBindId::Triangle:
        return "Triangle";
    case PspBindId::Square:
        return "Square";
    case PspBindId::LTrigger:
        return "L Trigger";
    case PspBindId::RTrigger:
        return "R Trigger";
    case PspBindId::Start:
        return "Start";
    case PspBindId::Select:
        return "Select";
    default:
        return "Cross (X)";
    }
}

const char *psp_bind_short(PspBindId id) {
    switch (id) {
    case PspBindId::Cross:
        return "X";
    case PspBindId::Circle:
        return "O";
    case PspBindId::Triangle:
        return "Triangle";
    case PspBindId::Square:
        return "Square";
    case PspBindId::LTrigger:
        return "L";
    case PspBindId::RTrigger:
        return "R";
    case PspBindId::Start:
        return "START";
    case PspBindId::Select:
        return "SEL";
    default:
        return "X";
    }
}

PspBindId step_psp_bind(PspBindId current, int delta) {
    const int n = static_cast<int>(PspBindId::Count);
    return static_cast<PspBindId>((static_cast<int>(current) + delta + n) % n);
}

void apply_controls_preset_jp(ControlsPrefs &ctrl, bool jp_style) {
    if (jp_style) {
        ctrl.confirm = PspBindId::Circle;
        ctrl.cancel = PspBindId::Cross;
    } else {
        ctrl.confirm = PspBindId::Cross;
        ctrl.cancel = PspBindId::Circle;
    }
}

void reset_controls_defaults(ControlsPrefs &ctrl) {
    ctrl = ControlsPrefs{};
}

const char *gui_font_scale_name(int scale) {
    switch (scale) {
    case 0:
        return "Compact";
    case 1:
        return "Clear (+1)";
    case 2:
        return "Large (+2)";
    case 3:
        return "XL (+3)";
    default:
        return "Clear (+1)";
    }
}

int step_box_opacity(int current, int delta) {
    static const int kSteps[] = {25, 45, 65, 85, 100};
    constexpr int kCount = static_cast<int>(sizeof(kSteps) / sizeof(kSteps[0]));
    int idx = 3;
    for (int i = 0; i < kCount; ++i) {
        if (current <= kSteps[i]) {
            idx = i;
            break;
        }
        idx = kCount - 1;
    }
    idx = std::max(0, std::min(kCount - 1, idx + delta));
    return kSteps[idx];
}

BoxColorId step_box_color(BoxColorId current, int delta) {
    const int n = static_cast<int>(BoxColorId::Count);
    const int idx = (static_cast<int>(current) + delta + n) % n;
    return static_cast<BoxColorId>(idx);
}

BoxSizeId step_box_size(BoxSizeId current, int delta) {
    const int n = static_cast<int>(BoxSizeId::Count);
    const int idx = (static_cast<int>(current) + delta + n) % n;
    return static_cast<BoxSizeId>(idx);
}

TextBoxPalette resolve_textbox_palette(const UiTheme &theme, const TextBoxPrefs &prefs) {
    const int op = std::max(15, std::min(100, prefs.opacity_pct));
    const std::uint8_t bg_a = static_cast<std::uint8_t>(op * 255 / 100);
    const std::uint8_t sp_a = static_cast<std::uint8_t>(std::min(255, bg_a + 28));

    auto make = [&](UiColor base, UiColor outer, UiColor inner, UiColor text, UiColor sp_bg, UiColor sp_text,
                    UiColor accent, UiColor ribbon, bool dark) -> TextBoxPalette {
        base.a = bg_a;
        sp_bg.a = sp_a;
        return {base, outer, inner, text, sp_bg, sp_text, accent, ribbon, dark};
    };

    BoxColorId effective = prefs.color;
    if (effective == BoxColorId::ThemeAuto) {
        effective = theme.light_ui ? BoxColorId::IvoryLace : BoxColorId::Midnight;
    }

    switch (effective) {
    case BoxColorId::IvoryLace:
        return make({252, 253, 255, 255}, {94, 138, 214, 225}, {176, 202, 242, 150}, {40, 46, 68, 255},
                    {255, 255, 255, 255}, {42, 62, 118, 255}, {58, 106, 198, 255}, {52, 58, 82, 225}, false);
    case BoxColorId::Midnight:
        return make({10, 16, 28, 255}, {112, 196, 255, 224}, {76, 134, 188, 112}, {238, 246, 255, 255},
                    {18, 28, 46, 255}, {182, 220, 252, 255}, {136, 208, 255, 255}, {148, 208, 255, 232},
                    true);
    case BoxColorId::SakuraRose:
        return make({255, 242, 247, 255}, {214, 126, 158, 228}, {240, 186, 206, 155}, {68, 38, 54, 255},
                    {255, 248, 251, 255}, {172, 62, 98, 255}, {198, 82, 118, 255}, {192, 92, 124, 225},
                    false);
    case BoxColorId::Hydrangea:
        return make({240, 238, 255, 255}, {126, 118, 210, 228}, {188, 182, 238, 155}, {44, 40, 74, 255},
                    {248, 246, 255, 255}, {88, 76, 172, 255}, {112, 98, 202, 255}, {108, 96, 188, 225},
                    false);
    case BoxColorId::SkyGlass:
        return make({64, 120, 204, 255}, {244, 250, 255, 232}, {198, 224, 255, 145}, {252, 254, 255, 255},
                    {48, 98, 180, 255}, {255, 255, 255, 255}, {226, 242, 255, 255}, {255, 255, 255, 230},
                    true);
    case BoxColorId::BlackRibbon:
        return make({26, 28, 36, 255}, {244, 246, 252, 220}, {188, 194, 210, 96}, {250, 250, 254, 255},
                    {38, 40, 52, 255}, {255, 255, 255, 255}, {236, 222, 242, 255}, {255, 255, 255, 225},
                    true);
    default:
        return make({252, 253, 255, 255}, {94, 138, 214, 225}, {176, 202, 242, 150}, {40, 46, 68, 255},
                    {255, 255, 255, 255}, {42, 62, 118, 255}, {58, 106, 198, 255}, {52, 58, 82, 225}, false);
    }
}

void draw_theme_background(SDL_Renderer *r, const UiTheme &theme, const std::vector<StarPoint> &stars,
                           float time, bool animate) {
    if (theme.id == ThemeId::SoraSky8Bit) {
        draw_sora_summer_sky(r, time, animate);
    } else {
        draw_twilight_lace_sky(r, theme, stars, time, animate);
    }
}

void save_ui_prefs(const std::string &data_dir, ThemeId theme, bool animate_bg, bool clock_333,
                   const TextBoxPrefs &box, const ControlsPrefs &ctrl) {
    std::ofstream out(data_dir + "/ui.cfg", std::ios::trunc);
    if (!out)
        return;
    out << "theme=" << static_cast<int>(theme) << '\n';
    out << "animate_bg=" << (animate_bg ? 1 : 0) << '\n';
    out << "clock_333=" << (clock_333 ? 1 : 0) << '\n';
    out << "box_opacity=" << box.opacity_pct << '\n';
    out << "box_color=" << static_cast<int>(box.color) << '\n';
    out << "box_size=" << static_cast<int>(box.size) << '\n';
    out << "box_style=" << static_cast<int>(box.style) << '\n';
    out << "screen_effects=" << (box.screen_effects ? 1 : 0) << '\n';
    out << "effects_speed=" << box.effects_speed << '\n';
    out << "text_speed=" << box.text_speed << '\n';
    out << "auto_speed=" << box.auto_speed << '\n';
    out << "auto_wait_voice=" << (box.auto_wait_voice ? 1 : 0) << '\n';
    out << "display_font=" << static_cast<int>(box.display_font) << '\n';
    out << "color_text=" << (box.color_text ? 1 : 0) << '\n';
    out << "skip_read_only=" << (box.skip_read_only ? 1 : 0) << '\n';
    out << "voice_sync=" << (box.voice_sync ? 1 : 0) << '\n';
    out << "gui_font=" << static_cast<int>(box.gui_font) << '\n';
    out << "gui_font_scale=" << box.gui_font_scale << '\n';
    out << "gui_style_titles=" << (box.gui_style_titles ? 1 : 0) << '\n';
    out << "hide_extras_notice=" << (box.hide_extras_notice ? 1 : 0) << '\n';
    out << "show_quick_bar=" << (box.show_quick_bar ? 1 : 0) << '\n';
    out << "show_status_pill=" << (box.show_status_pill ? 1 : 0) << '\n';
    out << "vol_master=" << box.vol_master << '\n';
    out << "vol_bgm=" << box.vol_bgm << '\n';
    out << "vol_sfx=" << box.vol_sfx << '\n';
    out << "vol_voice=" << box.vol_voice << '\n';
    out << "music_player_pc=" << (box.music_player_pc ? 1 : 0) << '\n';
    out << "ctrl_confirm=" << static_cast<int>(ctrl.confirm) << '\n';
    out << "ctrl_cancel=" << static_cast<int>(ctrl.cancel) << '\n';
    out << "ctrl_hide_ui=" << static_cast<int>(ctrl.hide_ui) << '\n';
    out << "ctrl_backlog=" << static_cast<int>(ctrl.backlog) << '\n';
    out << "ctrl_auto=" << static_cast<int>(ctrl.auto_mode) << '\n';
    out << "ctrl_swap_lr=" << (ctrl.swap_lr ? 1 : 0) << '\n';
}

void load_ui_prefs(const std::string &data_dir, ThemeId &theme, bool &animate_bg, bool &clock_333,
                   TextBoxPrefs &box, ControlsPrefs &ctrl) {
    auto parse_bind = [](const char *s, PspBindId fallback) -> PspBindId {
        const int v = std::atoi(s);
        if (v >= 0 && v < static_cast<int>(PspBindId::Count))
            return static_cast<PspBindId>(v);
        return fallback;
    };
    std::ifstream in(data_dir + "/ui.cfg");
    if (!in)
        return;
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
            line.pop_back();
        if (line.rfind("theme=", 0) == 0) {
            const int v = std::atoi(line.c_str() + 6);
            theme = (v == 1) ? ThemeId::SoraSky8Bit : ThemeId::NightRabbit;
        } else if (line.rfind("animate_bg=", 0) == 0) {
            animate_bg = (std::atoi(line.c_str() + 11) != 0);
        } else if (line.rfind("clock_333=", 0) == 0) {
            clock_333 = (std::atoi(line.c_str() + 10) != 0);
        } else if (line.rfind("box_opacity=", 0) == 0) {
            const int v = std::atoi(line.c_str() + 12);
            box.opacity_pct = std::max(25, std::min(100, v));
        } else if (line.rfind("box_color=", 0) == 0) {
            const int v = std::atoi(line.c_str() + 10);
            if (v >= 0 && v < static_cast<int>(BoxColorId::Count))
                box.color = static_cast<BoxColorId>(v);
        } else if (line.rfind("box_size=", 0) == 0) {
            const int v = std::atoi(line.c_str() + 9);
            if (v >= 0 && v < static_cast<int>(BoxSizeId::Count))
                box.size = static_cast<BoxSizeId>(v);
        } else if (line.rfind("box_style=", 0) == 0) {
            const int v = std::atoi(line.c_str() + 10);
            if (v >= 0 && v < static_cast<int>(BoxStyleId::Count))
                box.style = static_cast<BoxStyleId>(v);
        } else if (line.rfind("screen_effects=", 0) == 0) {
            box.screen_effects = (std::atoi(line.c_str() + 15) != 0);
        } else if (line.rfind("effects_speed=", 0) == 0) {
            box.effects_speed = std::max(1, std::min(5, std::atoi(line.c_str() + 14)));
        } else if (line.rfind("text_speed=", 0) == 0) {
            box.text_speed = std::max(1, std::min(5, std::atoi(line.c_str() + 11)));
        } else if (line.rfind("auto_speed=", 0) == 0) {
            box.auto_speed = std::max(0, std::min(4, std::atoi(line.c_str() + 11)));
        } else if (line.rfind("auto_wait_voice=", 0) == 0) {
            box.auto_wait_voice = (std::atoi(line.c_str() + 16) != 0);
        } else if (line.rfind("display_font=", 0) == 0) {
            const int v = std::atoi(line.c_str() + 13);
            if (v >= 0 && v < static_cast<int>(DisplayFontId::Count))
                box.display_font = static_cast<DisplayFontId>(v);
        } else if (line.rfind("color_text=", 0) == 0) {
            box.color_text = (std::atoi(line.c_str() + 11) != 0);
        } else if (line.rfind("skip_read_only=", 0) == 0) {
            box.skip_read_only = (std::atoi(line.c_str() + 15) != 0);
        } else if (line.rfind("voice_sync=", 0) == 0) {
            box.voice_sync = (std::atoi(line.c_str() + 11) != 0);
        } else if (line.rfind("gui_font=", 0) == 0) {
            const int v = std::atoi(line.c_str() + 9);
            if (v >= 0 && v < static_cast<int>(DisplayFontId::Count))
                box.gui_font = static_cast<DisplayFontId>(v);
        } else if (line.rfind("gui_font_scale=", 0) == 0) {
            box.gui_font_scale = std::max(0, std::min(3, std::atoi(line.c_str() + 15)));
        } else if (line.rfind("gui_style_titles=", 0) == 0) {
            box.gui_style_titles = (std::atoi(line.c_str() + 17) != 0);
        } else if (line.rfind("hide_extras_notice=", 0) == 0) {
            box.hide_extras_notice = (std::atoi(line.c_str() + 19) != 0);
        } else if (line.rfind("show_quick_bar=", 0) == 0) {
            box.show_quick_bar = (std::atoi(line.c_str() + 15) != 0);
        } else if (line.rfind("show_status_pill=", 0) == 0) {
            box.show_status_pill = (std::atoi(line.c_str() + 17) != 0);
        } else if (line.rfind("music_player_pc=", 0) == 0) {
            box.music_player_pc = (std::atoi(line.c_str() + 16) != 0);
        } else if (line.rfind("vol_master=", 0) == 0) {
            box.vol_master = std::max(0, std::min(100, std::atoi(line.c_str() + 11)));
        } else if (line.rfind("vol_bgm=", 0) == 0) {
            box.vol_bgm = std::max(0, std::min(100, std::atoi(line.c_str() + 8)));
        } else if (line.rfind("vol_sfx=", 0) == 0) {
            box.vol_sfx = std::max(0, std::min(100, std::atoi(line.c_str() + 8)));
        } else if (line.rfind("vol_voice=", 0) == 0) {
            box.vol_voice = std::max(0, std::min(100, std::atoi(line.c_str() + 10)));
        } else if (line.rfind("ctrl_confirm=", 0) == 0) {
            ctrl.confirm = parse_bind(line.c_str() + 13, PspBindId::Cross);
        } else if (line.rfind("ctrl_cancel=", 0) == 0) {
            ctrl.cancel = parse_bind(line.c_str() + 12, PspBindId::Circle);
        } else if (line.rfind("ctrl_hide_ui=", 0) == 0) {
            ctrl.hide_ui = parse_bind(line.c_str() + 13, PspBindId::Triangle);
        } else if (line.rfind("ctrl_backlog=", 0) == 0) {
            ctrl.backlog = parse_bind(line.c_str() + 13, PspBindId::Square);
        } else if (line.rfind("ctrl_auto=", 0) == 0) {
            ctrl.auto_mode = parse_bind(line.c_str() + 10, PspBindId::Start);
        } else if (line.rfind("ctrl_swap_lr=", 0) == 0) {
            ctrl.swap_lr = (std::atoi(line.c_str() + 13) != 0);
        }
    }
    if (ctrl.confirm == ctrl.cancel)
        reset_controls_defaults(ctrl);
}

} // namespace lr
