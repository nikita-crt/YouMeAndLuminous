#include "vn_engine.hpp"

#include "soft_ui.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace lr {
namespace {

constexpr int kScreenW = 480;
constexpr int kScreenH = 272;

void fill(SDL_Renderer *r, int x, int y, int w, int h, std::uint8_t cr, std::uint8_t cg, std::uint8_t cb,
          std::uint8_t ca) {
    SDL_Rect rect{x, y, w, h};
    SDL_SetRenderDrawColor(r, cr, cg, cb, ca);
    SDL_RenderFillRect(r, &rect);
}

std::string lower_str(std::string s) {
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::size_t utf8_snap_len(const std::string &s, std::size_t budget) {
    if (budget >= s.size())
        return s.size();
    std::size_t n = budget;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0u) == 0x80u)
        --n;
    return n;
}

Rgba character_dialogue_color(const std::string &speaker, bool dark_bg, Rgba fallback) {
    if (speaker.empty())
        return fallback;
    const std::string s = lower_str(speaker);
    if (s.find("miyuki") != std::string::npos || s.find("muramasa") != std::string::npos)
        return dark_bg ? Rgba{192, 228, 255, 255} : Rgba{34, 96, 158, 255};
    if (s.find("kanae") != std::string::npos)
        return dark_bg ? Rgba{255, 208, 228, 255} : Rgba{152, 52, 92, 255};
    if (s.find("rin") != std::string::npos)
        return dark_bg ? Rgba{224, 204, 255, 255} : Rgba{98, 52, 156, 255};
    if (s.find("rika") != std::string::npos)
        return dark_bg ? Rgba{255, 224, 188, 255} : Rgba{148, 86, 32, 255};
    if (s.find("natsuki") != std::string::npos)
        return dark_bg ? Rgba{202, 240, 222, 255} : Rgba{36, 118, 82, 255};
    if (s.find("keisuke") != std::string::npos)
        return dark_bg ? Rgba{210, 222, 238, 255} : Rgba{52, 74, 108, 255};
    return fallback;
}

} // namespace

static bool g_totono_retro_box = false;

void draw_retro_bevel_rect(SDL_Renderer *r, int x, int y, int w, int h, Rgba fill_c) {
    ui_fill(r, x, y, w, h, fill_c);
    // 3D beveled outer rim (light top/left, dark bottom/right)
    SDL_SetRenderDrawColor(r, 232, 234, 242, 255);
    SDL_RenderDrawLine(r, x, y, x + w - 1, y);
    SDL_RenderDrawLine(r, x, y, x, y + h - 1);
    SDL_SetRenderDrawColor(r, 88, 92, 108, 255);
    SDL_RenderDrawLine(r, x, y + h - 1, x + w - 1, y + h - 1);
    SDL_RenderDrawLine(r, x + w - 1, y, x + w - 1, y + h - 1);
    SDL_SetRenderDrawColor(r, 128, 134, 152, 255);
    SDL_RenderDrawLine(r, x + 2, y + 2, x + w - 3, y + 2);
    SDL_RenderDrawLine(r, x + 2, y + 2, x + 2, y + h - 3);
    SDL_SetRenderDrawColor(r, 208, 212, 224, 255);
    SDL_RenderDrawLine(r, x + 2, y + h - 3, x + w - 3, y + h - 3);
    SDL_RenderDrawLine(r, x + w - 3, y + 2, x + w - 3, y + h - 3);
}

void VnEngine::render_choices(float elapsed) const {
    (void)elapsed;
    if (pending_choices_.empty())
        return;
    SoftText &st = soft_text();
    const int count = static_cast<int>(pending_choices_.size());

    // Miyuki's retro pink-bordered "Select" quiz box (matches PC screenshot)
    const bool is_quiz = (retro_box_active_ || tone_type_ == "retro" || line_.rfind("Q. ", 0) == 0);
    if (is_quiz) {
        const int bw = 420;
        const int row_h = 20;
        const int bh = std::max(64, 18 + count * row_h);
        const int bx = (kScreenW - bw) / 2;
        const int by = kScreenH - bh - 12;

        // Pink "Select" tab on top-right
        const int tab_w = 112;
        const int tab_h = 18;
        const int tx = bx + bw - tab_w;
        const int ty = by - tab_h;
        ui_fill(renderer_, tx, ty, tab_w, tab_h, {220, 108, 138, 255});
        SDL_SetRenderDrawColor(renderer_, 244, 168, 190, 255);
        SDL_RenderDrawLine(renderer_, tx, ty, tx + tab_w - 1, ty);
        SDL_RenderDrawLine(renderer_, tx, ty, tx, ty + tab_h - 1);
        st.draw_center(tx + tab_w / 2, ty + 2, "Select", {255, 250, 252, 255}, 12, FontKind::Body);

        // Beveled slate-gray choice box with pink border
        ui_fill(renderer_, bx - 2, by - 2, bw + 4, bh + 4, {220, 108, 138, 255});
        draw_retro_bevel_rect(renderer_, bx, by, bw, bh, {168, 174, 188, 250});

        for (int i = 0; i < count; ++i) {
            const bool sel = (i == choice_sel_);
            const std::string &lbl = pending_choices_[static_cast<std::size_t>(i)].text;
            const int ly = by + 10 + i * row_h;
            const int tw = st.measure_width(lbl, 12, FontKind::Body);
            const Rgba tc = sel ? Rgba{188, 42, 84, 255} : Rgba{76, 78, 118, 255};
            st.draw(bx + 34, ly, lbl, tc, 12, FontKind::Body);
            SDL_SetRenderDrawColor(renderer_, tc.r, tc.g, tc.b, 220);
            SDL_RenderDrawLine(renderer_, bx + 34, ly + 15, bx + 34 + tw, ly + 15);
            if (sel) {
                ui_draw_diamond(renderer_, bx + 20, ly + 8, 3, {220, 74, 114, 255});
            }
        }
        return;
    }
    const int bw = 444;
    const int gap = 9;
    const int x = (kScreenW - bw) / 2;
    const int text_max_w = bw - 64;

    struct Layout {
        std::vector<std::string> lines;
        int font_sz{};
        int line_h{};
        int bh{};
    };
    std::vector<Layout> layouts(static_cast<std::size_t>(count));
    int total_h = 0;
    for (int i = 0; i < count; ++i) {
        const std::string &lbl = pending_choices_[static_cast<std::size_t>(i)].text;
        Layout &ly = layouts[static_cast<std::size_t>(i)];
        ly.font_sz = 11;
        ly.line_h = 14;
        ly.lines = st.wrap_px(lbl, text_max_w, ly.font_sz, FontKind::Body);
        if (ly.lines.size() > 1u) {
            ly.font_sz = 10;
            ly.line_h = 13;
            ly.lines = st.wrap_px(lbl, text_max_w, ly.font_sz, FontKind::Body);
        }
        if (ly.lines.empty())
            ly.lines.push_back(lbl);
        const int max_lines = (count >= 3) ? 4 : 5;
        if (static_cast<int>(ly.lines.size()) > max_lines) {
            ly.lines.resize(static_cast<std::size_t>(max_lines));
        }
        ly.bh = std::max(32, 12 + static_cast<int>(ly.lines.size()) * ly.line_h);
        total_h += ly.bh;
        if (i > 0)
            total_h += gap;
    }

    const int max_stack_h = kScreenH - 42;
    int start_y = (224 - total_h) / 2;
    if (start_y + total_h > max_stack_h)
        start_y = max_stack_h - total_h;
    if (start_y < 10)
        start_y = 10;

    ui_fill(renderer_, 0, 0, kScreenW, kScreenH, light_theme_ ? Rgba{18, 24, 46, 92} : Rgba{8, 14, 24, 118});
    int cur_y = start_y;
    for (int i = 0; i < count; ++i) {
        const bool sel = (i == choice_sel_);
        const Layout &ly = layouts[static_cast<std::size_t>(i)];
        const int y = cur_y;
        if (light_theme_) {
            const Rgba bg = sel ? Rgba{72, 122, 210, 238} : Rgba{252, 253, 255, 228};
            const Rgba outer = sel ? Rgba{255, 255, 255, 240} : Rgba{112, 152, 222, 225};
            const Rgba inner = sel ? Rgba{210, 230, 255, 165} : Rgba{180, 204, 242, 130};
            ui_draw_double_card(renderer_, x, y, bw, ly.bh, 12, bg, outer, inner, {28, 56, 118, 62});
            if (sel) {
                ui_draw_ribbon_bow(renderer_, x + 18, y + ly.bh / 2, {255, 255, 255, 220},
                                   {198, 222, 255, 255});
                ui_draw_ribbon_bow(renderer_, x + bw - 18, y + ly.bh / 2, {255, 255, 255, 220},
                                   {198, 222, 255, 255});
            }
        } else {
            const Rgba bg = sel ? Rgba{74, 24, 48, 242} : Rgba{24, 14, 26, 234};
            const Rgba outer = sel ? Rgba{255, 92, 138, 242} : Rgba{108, 198, 248, 208};
            const Rgba inner = sel ? Rgba{255, 168, 198, 140} : Rgba{92, 152, 208, 104};
            ui_draw_double_card(renderer_, x, y, bw, ly.bh, 12, bg, outer, inner, {4, 6, 12, 124});
            if (sel) {
                ui_draw_ribbon_bow(renderer_, x + 18, y + ly.bh / 2, {148, 208, 255, 240},
                                   {240, 248, 255, 255});
                ui_draw_ribbon_bow(renderer_, x + bw - 18, y + ly.bh / 2, {148, 208, 255, 240},
                                   {240, 248, 255, 255});
            }
        }
        const Rgba txt_c = (light_theme_ && !sel) ? Rgba{42, 48, 68, 255} : Rgba{238, 246, 255, 255};
        const int block_h = static_cast<int>(ly.lines.size()) * ly.line_h;
        int ty = y + (ly.bh - block_h) / 2;
        for (const std::string &ln : ly.lines) {
            st.draw_center(x + bw / 2, ty, ln, txt_c, ly.font_sz, FontKind::Body);
            ty += ly.line_h;
        }
        cur_y += ly.bh + gap;
    }

    const char *hint_txt = "Up / Down: Choose   Confirm: Pick";
    const int hint_w = std::min(kScreenW - 24, std::max(192, st.measure_width(hint_txt, 10, FontKind::Body) + 28));
    const int hint_y = std::min(kScreenH - 24, start_y + total_h + 10);
    ui_fill_round_rect(renderer_, (kScreenW - hint_w) / 2, hint_y, hint_w, 19, 9, {10, 16, 28, 204});
    st.draw_center(kScreenW / 2, hint_y + 3, hint_txt, {248, 250, 255, 255}, 10, FontKind::Body);
}

void VnEngine::render_phone(float elapsed) const {
    (void)elapsed;
    SoftText &st = soft_text();
    const bool miyuki = (phone_mode_ == "miyuki");
    // Authentic PC smartphone palette (matte charcoal body, teal-blue keys, sage-mint call button)
    const Rgba body_bg = {44, 49, 49, 252};
    const Rgba body_edge = {86, 94, 94, 255};
    const Rgba screen_bg = {18, 24, 28, 255};
    const Rgba key_bg = {28, 73, 103, 250};
    const Rgba key_sel = {62, 128, 168, 255};
    const Rgba call_bg = {114, 172, 152, 255};
    const Rgba call_sel = {147, 181, 170, 255};
    const Rgba back_bg = {26, 26, 26, 255};
    const Rgba back_sel = {94, 94, 94, 255};
    const Rgba owner_accent = miyuki ? Rgba{236, 134, 166, 255} : Rgba{142, 206, 224, 255};

    ui_fill(renderer_, 0, 0, kScreenW, kScreenH, {4, 6, 10, 160});

    // Proportioned to PC sma_base.png (318x576 -> 150x260 on PSP)
    const int pw = 152;
    const int ph = 260;
    const int px = (kScreenW - pw) / 2;
    const int py = (kScreenH - ph) / 2;
    ui_fill_round_rect(renderer_, px + 3, py + 4, pw, ph, 14, {0, 0, 0, 145});
    ui_fill_round_rect(renderer_, px, py, pw, ph, 14, body_bg);
    ui_stroke_round_rect(renderer_, px, py, pw, ph, 14, body_edge);

    // Top earpiece slit
    ui_fill_round_rect(renderer_, px + (pw - 36) / 2, py + 8, 36, 3, 2, {22, 24, 24, 255});

    // Display screen (clean status bar + dialed number readout)
    const int sx = px + 9;
    const int sy = py + 17;
    const int sw = pw - 18;
    const int sh = 50;
    ui_fill(renderer_, sx, sy, sw, sh, screen_bg);
    ui_stroke_round_rect(renderer_, sx, sy, sw, sh, 2, {68, 76, 78, 255});
    // Tiny status strip
    ui_fill(renderer_, sx + 1, sy + 1, sw - 2, 13, {28, 36, 40, 255});
    st.draw(sx + 5, sy + 2, miyuki ? "MIYUKI" : "AOI", owner_accent, 8, FontKind::Body);
    st.draw(sx + sw - 28, sy + 2, "100%", {188, 200, 204, 255}, 8, FontKind::Body);

    const std::string disp = phone_digits_.empty() ? "Enter number..." : phone_digits_;
    st.draw_center(px + pw / 2, sy + 24, disp,
                   phone_digits_.empty() ? Rgba{128, 142, 148, 255} : Rgba{254, 254, 254, 255},
                   phone_digits_.empty() ? 9 : 14, FontKind::Title);

    // 3x5 flat keypad grid matching PC smartphone layout
    static const char *kLabels[15] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "0", "#", "DEL", "CALL", "BACK"};
    const int kw = 42;
    const int kh = 30;
    const int gx = 4;
    const int gy = 4;
    const int start_x = px + (pw - (kw * 3 + gx * 2)) / 2;
    const int start_y = sy + sh + 7;
    for (int i = 0; i < 15; ++i) {
        const int col = i % 3;
        const int row = i / 3;
        const int kx = start_x + col * (kw + gx);
        const int ky = start_y + row * (kh + gy);
        const bool sel = (i == phone_sel_);
        Rgba bg = sel ? key_sel : key_bg;
        if (i == 13)
            bg = sel ? call_sel : call_bg;
        else if (i == 12 || i == 14)
            bg = sel ? back_sel : back_bg;
        ui_fill_round_rect(renderer_, kx, ky, kw, kh, 3, bg);
        if (sel)
            ui_stroke_round_rect(renderer_, kx, ky, kw, kh, 3, {254, 254, 254, 235});
        const Rgba fg = (i == 13 && sel) ? Rgba{18, 26, 24, 255} : Rgba{254, 254, 254, 255};
        st.draw_center(kx + kw / 2, ky + 9, kLabels[i], fg, (i >= 12) ? 9 : 12, FontKind::Title);
    }

    // Minimalist bottom home indicator
    ui_fill_round_rect(renderer_, px + (pw - 38) / 2, py + ph - 9, 38, 3, 2, {118, 126, 128, 200});
}

void VnEngine::render_backlog() const {
    SoftText &st = soft_text();
    const Rgba bg = light_theme_ ? Rgba{255, 250, 253, 242} : Rgba{22, 11, 24, 242};
    const Rgba outer = light_theme_ ? Rgba{218, 72, 122, 228} : Rgba{255, 112, 158, 222};
    const Rgba inner = light_theme_ ? Rgba{92, 180, 232, 150} : Rgba{92, 200, 255, 112};
    const Rgba title_c = light_theme_ ? Rgba{194, 52, 102, 255} : Rgba{255, 168, 198, 255};
    const Rgba txt_c = light_theme_ ? Rgba{48, 28, 44, 255} : Rgba{254, 238, 246, 255};
    const Rgba muted_c = light_theme_ ? Rgba{108, 76, 100, 255} : Rgba{192, 216, 242, 255};
    const Rgba line_c = light_theme_ ? Rgba{228, 148, 182, 178} : Rgba{188, 86, 128, 152};
    const Rgba sel_bg = light_theme_ ? Rgba{248, 224, 236, 224} : Rgba{86, 28, 56, 220};

    ui_draw_double_card(renderer_, 12, 10, kScreenW - 24, kScreenH - 20, 12, bg, outer, inner,
                        {14, 16, 36, 95});
    ui_draw_ribbon_bow(renderer_, 32, 25, title_c,
                       light_theme_ ? Rgba{255, 255, 255, 255} : Rgba{255, 248, 232, 255});
    st.draw(46, 16, "Backlog", title_c, 15, FontKind::Title);
    ui_draw_prompt_bar(renderer_, 206, 25,
                       {
                           {ButtonIcon::Dpad, "Select"},
                           {ButtonIcon::Cross, "Jump/Voice"},
                           {ButtonIcon::Circle, "Close"},
                       },
                       muted_c, 10, 12);
    ui_draw_lace_divider(renderer_, 24, 37, kScreenW - 48, line_c, outer);

    if (backlog_.empty()) {
        st.draw_center(kScreenW / 2, 122, "No dialogue lines yet.", muted_c, 12, FontKind::Body);
        return;
    }

    const int n = static_cast<int>(backlog_.size());
    const int win_end = std::min(n, std::max(4, backlog_sel_ + 2));
    const int win_start = std::max(0, win_end - 4);
    int y = 44;
    for (int i = win_start; i < win_end && y < kScreenH - 28; ++i) {
        const BacklogEntry &e = backlog_[static_cast<std::size_t>(i)];
        const bool is_sel = (i == backlog_sel_);
        const auto lines = st.wrap_px(e.line, kScreenW - 78, 11, FontKind::Body);
        const int shown_lines = std::min<int>(static_cast<int>(lines.size()), 2);
        const int block_h = (e.speaker.empty() ? 4 : 18) + shown_lines * 13 + 4;
        if (is_sel)
            ui_fill_round_rect(renderer_, 24, y - 2, kScreenW - 48, block_h, 8, sel_bg);
        if (!e.speaker.empty()) {
            ui_draw_diamond(renderer_, 32, y + 7, 2, title_c);
            st.draw(40, y, e.speaker + (e.voice.empty() ? "" : "  [Voice]"), title_c, 11, FontKind::Body);
            y += 14;
        }
        for (int li = 0; li < shown_lines && y < kScreenH - 24; ++li) {
            st.draw(40, y, lines[static_cast<std::size_t>(li)], txt_c, 11, FontKind::Body);
            y += 13;
        }
        if (i + 1 < win_end && y < kScreenH - 36) {
            ui_draw_lace_divider(renderer_, 32, y + 5, kScreenW - 64, line_c, muted_c);
        }
        y += 11;
    }
}

void VnEngine::render_quick_bar(const UiTheme &theme) const {
    if (!textbox_prefs_.show_quick_bar)
        return;
    const TextBoxPalette pal = resolve_textbox_palette(theme, textbox_prefs_);
    const Rgba bg = pal.dark_bg ? Rgba{16, 20, 44, 212} : Rgba{250, 252, 255, 224};
    const Rgba out = pal.dark_bg ? Rgba{160, 162, 220, 175} : Rgba{106, 148, 216, 195};
    const Rgba idle = pal.dark_bg ? Rgba{236, 238, 252, 248} : Rgba{40, 56, 94, 248};
    const int w = 456, h = 15;
    const int x = (kScreenW - w) / 2;
    const int y = kScreenH - 15;
    ui_fill_round_rect(renderer_, x, y, w, h, 7, bg);
    ui_stroke_round_rect(renderer_, x, y, w, h, 7, out);

    auto bind_icon = [](PspBindId id) -> ButtonIcon {
        switch (id) {
        case PspBindId::Cross:
            return ButtonIcon::Cross;
        case PspBindId::Circle:
            return ButtonIcon::Circle;
        case PspBindId::Triangle:
            return ButtonIcon::Triangle;
        case PspBindId::Square:
            return ButtonIcon::Square;
        case PspBindId::LTrigger:
            return ButtonIcon::L;
        case PspBindId::RTrigger:
            return ButtonIcon::R;
        case PspBindId::Start:
            return ButtonIcon::Start;
        case PspBindId::Select:
            return ButtonIcon::Select;
        default:
            return ButtonIcon::Cross;
        }
    };

    // Reflect live remapped Controls settings so the legend always matches actual buttons.
    std::vector<PromptItem> items = {
        {ButtonIcon::Arrows, "Back/Skip"},
        {ButtonIcon::Dpad, "Voice"},
        {bind_icon(ctrl_prefs_.backlog), "Log"},
        {bind_icon(ctrl_prefs_.hide_ui), "UI"},
        {bind_icon(ctrl_prefs_.auto_mode), auto_mode_ ? "AUTO*" : "Auto"},
        {ButtonIcon::LR, "Scene"},
        {bind_icon(ctrl_prefs_.cancel), "Menu"},
    };
    ui_draw_prompt_bar_center(renderer_, kScreenW / 2, y + h / 2, items, idle, 8, 8);
}

void draw_styled_textbox(SDL_Renderer *r, const UiTheme &theme, const TextBoxPrefs &prefs,
                         const std::string &speaker, const std::string &text, float elapsed,
                         bool show_advance_prompt, bool is_end_msg, std::size_t visible_chars) {
    SoftText &st = soft_text();
    struct BypassGuiFontGuard {
        SoftText &s;
        explicit BypassGuiFontGuard(SoftText &st_) : s(st_) { s.set_bypass_gui_font(true); }
        ~BypassGuiFontGuard() { s.set_bypass_gui_font(false); }
    } bypass_guard(st);
    const TextBoxPalette pal = resolve_textbox_palette(theme, prefs);
    const FontKind body_kind = display_font_kind(prefs.display_font);
    const Rgba line_color =
        prefs.color_text ? character_dialogue_color(speaker, pal.dark_bg, pal.text) : pal.text;

    int bw = 456, bh = 80, font_sz = 12, line_h = 16, max_lines = 4;
    if (prefs.size == BoxSizeId::Compact) {
        bw = 440;
        bh = 62;
        font_sz = 11;
        line_h = 14;
        max_lines = 3;
    } else if (prefs.size == BoxSizeId::Large) {
        bw = 464;
        bh = 98;
        font_sz = 13;
        line_h = 17;
        max_lines = 5;
    }
    if (prefs.gui_font_scale >= 2) {
        line_h += 1;
        bh += max_lines;
    }

    // Hide protagonist nameplate ("Shinichi") for first-person immersion; backlog keeps the speaker.
    const std::string sp_low = lower_str(speaker);
    const std::string shown_speaker =
        (sp_low == "shinichi" || sp_low == "shinichi susuki") ? std::string() : speaker;

    if (prefs.style == BoxStyleId::Original) {
        const bool is_quiz_q = (text.rfind("Q. ", 0) == 0);
        if (g_totono_retro_box || is_quiz_q) {
            // Totono retro Windows-9x beveled slate-gray slab (meta/horror scenes & Miyuki quiz)
            bw = is_quiz_q ? 420 : 454;
            bh = (prefs.size == BoxSizeId::Compact) ? 56 : ((prefs.size == BoxSizeId::Large) ? 86 : 70);
            const int bx = (kScreenW - bw) / 2;
            const int by = is_quiz_q ? 58 : (kScreenH - bh - (prefs.show_quick_bar ? 15 : 8));
            draw_retro_bevel_rect(r, bx, by, bw, bh, {178, 184, 198, 248});
            if (!is_quiz_q && !shown_speaker.empty()) {
                const int sp_sz = std::max(10, font_sz - 1);
                const int sw = std::max(64, st.measure_width(shown_speaker, sp_sz, FontKind::Title) + 18);
                draw_retro_bevel_rect(r, bx, by - 19, sw, 19, {186, 192, 206, 250});
                st.draw(bx + 9, by - 16, shown_speaker, {30, 32, 60, 255}, sp_sz, FontKind::Title);
            }
            const Rgba fg = is_quiz_q ? Rgba{20, 84, 50, 255} : Rgba{32, 34, 62, 255};
            const int pad_x = 24;
            const int pad_y = 12;
            const auto lines = st.wrap_px(text, bw - pad_x * 2, font_sz, FontKind::Body);
            std::size_t budget = visible_chars;
            for (int i = 0; i < static_cast<int>(lines.size()) && i < max_lines; ++i) {
                if (budget == 0)
                    break;
                const std::string &full_line = lines[static_cast<std::size_t>(i)];
                const int ly = by + pad_y + i * line_h;
                if (budget >= full_line.size()) {
                    budget -= full_line.size();
                    st.draw(bx + pad_x, ly, full_line, fg, font_sz, FontKind::Body);
                } else {
                    const std::size_t snap = utf8_snap_len(full_line, budget);
                    const int clip_w = st.measure_width(full_line.substr(0, snap), font_sz, FontKind::Body);
                    if (clip_w > 0)
                        st.draw_clipped(bx + pad_x, ly, full_line, fg, clip_w, font_sz, FontKind::Body);
                    budget = 0;
                }
            }
            if (show_advance_prompt && !is_quiz_q) {
                const int ay = by + bh - 12 + static_cast<int>(std::sin(elapsed * 4.2f) * 1.5f);
                ui_draw_diamond(r, bx + bw - 14, ay, 3, {32, 34, 62, 245});
            }
            return;
        }
        // You and Me and Her (Nitroplus) authentic PC style: full-width feathered white bottom gradient,
        // clean dark charcoal sans-serif text, auto-expanding height so 3-4 line paragraphs never clip,
        // minimalist chevron, and subtle SKIP/AUTO labels.
        const FontKind pc_kind = FontKind::Body;
        const int pc_font_sz = std::max(10, font_sz);
        const int pc_line_h = pc_font_sz + 3;
        const int tx = 52;
        const int tw = 316;
        const auto wrapped_lines = is_end_msg ? std::vector<std::string>{} : st.wrap_px(text, tw, pc_font_sz, pc_kind);
        const int eff_lines = is_end_msg ? 2 : std::max(1, std::min(5, static_cast<int>(wrapped_lines.size())));
        const int base_grad_h = (prefs.size == BoxSizeId::Compact) ? 62 : ((prefs.size == BoxSizeId::Large) ? 92 : 76);
        const int need_h = eff_lines * pc_line_h + 26 + (shown_speaker.empty() ? 0 : 12);
        const int grad_h = std::max(base_grad_h, std::min(118, need_h));
        const int fade_top = 28;
        const int gy0 = kScreenH - grad_h - fade_top;
        const int op_mul = std::max(55, std::min(100, prefs.opacity_pct));
        static SDL_Texture *s_feather_tex = nullptr;
        static SDL_Renderer *s_feather_ren = nullptr;
        static int s_feather_op = -1;
        if (s_feather_tex != nullptr && (s_feather_ren != r || s_feather_op != op_mul)) {
            SDL_DestroyTexture(s_feather_tex);
            s_feather_tex = nullptr;
        }
        if (s_feather_tex == nullptr) {
            // Leave px[0] fully transparent and use Nearest sampling so PSP GU's default
            // GU_REPEAT wrap mode never bleeds the opaque bottom row onto the top edge!
            std::uint32_t px[fade_top];
            for (int dy = 0; dy < fade_top; ++dy) {
                float t = static_cast<float>(dy) / static_cast<float>(fade_top - 1);
                t = t * t * (3.f - 2.f * t);
                const std::uint8_t a = (dy == 0)
                                           ? std::uint8_t{0}
                                           : static_cast<std::uint8_t>(std::min(252.f, t * 246.f * (op_mul / 100.f)));
                px[dy] = (static_cast<std::uint32_t>(a) << 24) | 0x00FFFFFFu;
            }
            s_feather_tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 1, fade_top);
            if (s_feather_tex != nullptr) {
                SDL_UpdateTexture(s_feather_tex, nullptr, px, 4);
                SDL_SetTextureBlendMode(s_feather_tex, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(s_feather_tex, SDL_ScaleModeNearest);
                s_feather_ren = r;
                s_feather_op = op_mul;
            }
        }
        if (s_feather_tex != nullptr) {
            SDL_Rect fd{0, gy0, kScreenW, fade_top};
            SDL_RenderCopy(r, s_feather_tex, nullptr, &fd);
        }
        const std::uint8_t solid_a = static_cast<std::uint8_t>(std::min(252.f, 246.f * (op_mul / 100.f)));
        fill(r, 0, gy0 + fade_top, kScreenW, grad_h, 255, 255, 255, solid_a);

        const Rgba pc_fg{30, 30, 36, 255};
        const Rgba pc_muted{128, 132, 142, 235};
        const int text_y = kScreenH - 12 - eff_lines * pc_line_h;
        if (!shown_speaker.empty()) {
            const int sp_sz = std::max(10, pc_font_sz - 1);
            st.draw(tx, text_y - 16, shown_speaker, {52, 54, 68, 255}, sp_sz, FontKind::Title);
        }
        if (is_end_msg) {
            st.draw(tx, text_y, "End of converted scenario.", pc_fg, pc_font_sz, pc_kind);
            st.draw(tx, text_y + pc_line_h + 2, "Press Confirm for next scene, or Back for menu.",
                    {84, 88, 104, 255}, std::max(9, pc_font_sz - 1), pc_kind);
        } else {
            std::size_t budget = visible_chars;
            for (int i = 0; i < eff_lines; ++i) {
                if (budget == 0)
                    break;
                const std::string &full_line = wrapped_lines[static_cast<std::size_t>(i)];
                const int ly = text_y + i * pc_line_h;
                if (budget >= full_line.size()) {
                    budget -= full_line.size();
                    st.draw(tx, ly, full_line, pc_fg, pc_font_sz, pc_kind);
                } else {
                    const std::size_t snap = utf8_snap_len(full_line, budget);
                    const int clip_w = st.measure_width(full_line.substr(0, snap), pc_font_sz, pc_kind);
                    if (clip_w > 0)
                        st.draw_clipped(tx, ly, full_line, pc_fg, clip_w, pc_font_sz, pc_kind);
                    budget = 0;
                }
            }
        }
        if (show_advance_prompt) {
            const int cx = 384;
            const int cy = kScreenH - 22 + static_cast<int>(std::sin(elapsed * 4.0f) * 1.5f);
            SDL_SetRenderDrawColor(r, 138, 142, 152, 235);
            SDL_RenderDrawLine(r, cx - 5, cy - 2, cx, cy + 3);
            SDL_RenderDrawLine(r, cx, cy + 3, cx + 5, cy - 2);
            SDL_RenderDrawLine(r, cx - 5, cy - 1, cx, cy + 4);
            SDL_RenderDrawLine(r, cx, cy + 4, cx + 5, cy - 1);
        }
        st.draw(418, kScreenH - 31, "- SKIP", pc_muted, 8, FontKind::Body);
        st.draw(418, kScreenH - 20, "- AUTO", pc_muted, 8, FontKind::Body);
        return;
    }

    const int bx = (kScreenW - bw) / 2;
    const int by = kScreenH - bh - (prefs.show_quick_bar ? 15 : 4);

    const Rgba box_shadow = pal.dark_bg
                                ? Rgba{8, 8, 22, static_cast<std::uint8_t>(prefs.opacity_pct * 85 / 100)}
                                : Rgba{24, 48, 108, static_cast<std::uint8_t>(prefs.opacity_pct * 52 / 100)};
    ui_draw_double_card(r, bx, by, bw, bh, 12, pal.bg, pal.outer, pal.inner, box_shadow);
    ui_draw_ribbon_bow(r, bx + bw / 2, by, pal.outer,
                       pal.dark_bg ? Rgba{252, 244, 222, 255} : Rgba{255, 255, 255, 255});

    const bool soft_shadow = (prefs.opacity_pct <= 55);
    const Rgba txt_shadow = pal.dark_bg ? Rgba{0, 0, 0, 185} : Rgba{255, 255, 255, 195};

    if (!shown_speaker.empty()) {
        const int sp_sz = std::max(11, font_sz);
        const int sw = std::max(84, st.measure_width(shown_speaker, sp_sz, FontKind::Title) + 32);
        ui_fill_round_rect(r, bx + 10, by - 20, sw, 22, 10, pal.speaker_bg);
        ui_stroke_round_rect(r, bx + 10, by - 20, sw, 22, 10, pal.outer);
        ui_draw_diamond(r, bx + 22, by - 9, 3, pal.ribbon);
        st.draw(bx + 30, by - 16, shown_speaker, prefs.color_text ? line_color : pal.speaker_text, sp_sz,
                FontKind::Title);
    }

    const int pad_x = 18;
    const int pad_y = (prefs.size == BoxSizeId::Compact) ? 10 : 12;
    if (is_end_msg) {
        st.draw_shadow(bx + pad_x, by + pad_y + 2, "End of converted scenario.", pal.text,
                       soft_shadow ? txt_shadow : Rgba{0, 0, 0, 0}, font_sz, body_kind);
        st.draw_shadow(bx + pad_x, by + pad_y + line_h + 4, "Press Confirm for next scene, or Back for menu.",
                       pal.speaker_text, soft_shadow ? txt_shadow : Rgba{0, 0, 0, 0},
                       std::max(10, font_sz - 1), body_kind);
    } else {
        // Render each full line ONCE to a single texture and clip horizontally for typewriter reveal!
        // Zero per-character TTF rasterization, zero cache thrash, zero flicker on PSP!
        const auto lines = st.wrap_px(text, bw - pad_x * 2, font_sz, body_kind);
        std::size_t budget = visible_chars;
        for (int i = 0; i < static_cast<int>(lines.size()) && i < max_lines; ++i) {
            if (budget == 0)
                break;
            const std::string &full_line = lines[static_cast<std::size_t>(i)];
            const int ly = by + pad_y + i * line_h;
            if (budget >= full_line.size()) {
                budget -= full_line.size();
                if (soft_shadow)
                    st.draw_shadow(bx + pad_x, ly, full_line, line_color, txt_shadow, font_sz, body_kind);
                else
                    st.draw(bx + pad_x, ly, full_line, line_color, font_sz, body_kind);
            } else {
                const std::size_t snap = utf8_snap_len(full_line, budget);
                const int clip_w = st.measure_width(full_line.substr(0, snap), font_sz, body_kind);
                if (clip_w > 0) {
                    if (soft_shadow) {
                        st.draw_shadow_clipped(bx + pad_x, ly, full_line, line_color, txt_shadow, clip_w,
                                               font_sz, body_kind);
                    } else {
                        st.draw_clipped(bx + pad_x, ly, full_line, line_color, clip_w, font_sz, body_kind);
                    }
                }
                budget = 0;
            }
        }
    }

    if (show_advance_prompt) {
        const float pulse = 0.45f + 0.55f * (0.5f + 0.5f * std::sin(elapsed * 4.2f));
        const int dy = static_cast<int>(std::sin(elapsed * 4.2f) * 1.5f);
        ui_draw_diamond(r, bx + bw - 16, by + bh - 14 + dy, 4,
                        {pal.accent.r, pal.accent.g, pal.accent.b, static_cast<std::uint8_t>(pulse * 255.f)});
    }
}

void VnEngine::render(float elapsed, bool paused) {
    last_elapsed_ = elapsed;
    if (!paused)
        tick_playtime(elapsed);

    // Smooth camera pan, zoom & decaying screen shake
    int cam_dx = cam_to_x_, cam_dy = cam_to_y_;
    if (textbox_prefs_.screen_effects && cam_start_ != -1.f) {
        if (cam_start_ < 0.f)
            cam_start_ = elapsed;
        const float ct = (elapsed - cam_start_) / std::max(0.05f, cam_dur_);
        if (ct >= 1.0f) {
            cam_start_ = -1.f;
        } else {
            const float u = std::max(0.f, std::min(1.f, ct));
            const float ease = 1.f - (1.f - u) * (1.f - u); // smooth Dxl1d deceleration matching PC
            cam_dx = cam_from_x_ + static_cast<int>((cam_to_x_ - cam_from_x_) * ease);
            cam_dy = cam_from_y_ + static_cast<int>((cam_to_y_ - cam_from_y_) * ease);
        }
    } else if (!textbox_prefs_.screen_effects) {
        cam_dx = cam_dy = 0;
    }
    float cam_zoom = cam_zoom_to_;
    if (textbox_prefs_.screen_effects && cam_zoom_start_ >= 0.f) {
        if (cam_zoom_start_ == 0.f)
            cam_zoom_start_ = elapsed;
        const float zt = (elapsed - cam_zoom_start_) / std::max(0.08f, cam_zoom_dur_);
        if (zt >= 1.0f) {
            cam_zoom_start_ = -1.f;
        } else {
            const float u = std::max(0.f, std::min(1.f, zt));
            const float ease = 1.f - (1.f - u) * (1.f - u);
            cam_zoom = cam_zoom_from_ + (cam_zoom_to_ - cam_zoom_from_) * ease;
        }
    } else if (!textbox_prefs_.screen_effects) {
        cam_zoom = 1.0f;
    }
    if (textbox_prefs_.screen_effects && shake_amp_ > 0) {
        if (shake_start_ < 0.f)
            shake_start_ = elapsed;
        const float st_t = (elapsed - shake_start_) / std::max(0.05f, shake_dur_);
        if (st_t >= 1.0f) {
            shake_amp_ = 0;
            shake_start_ = -1.f;
        } else {
            const float decay = 1.f - std::max(0.f, st_t);
            cam_dx += static_cast<int>(std::sin(elapsed * 62.f) * static_cast<float>(shake_amp_) * decay);
            cam_dy += static_cast<int>(std::cos(elapsed * 54.f) * static_cast<float>(shake_amp_) * decay * 0.6f);
        }
    }
    // Guarantee mathematically that camera pan + shake NEVER exposes black borders!
    if (textbox_prefs_.screen_effects && (cam_dx != 0 || cam_dy != 0)) {
        const float req_zx = 1.02f + (2.0f * std::abs(cam_dx)) / static_cast<float>(kScreenW);
        const float req_zy = 1.02f + (2.0f * std::abs(cam_dy)) / static_cast<float>(kScreenH);
        cam_zoom = std::max(cam_zoom, std::max(req_zx, req_zy));
    }

    auto draw_bg_layer = [&](SDL_Texture *tex, bool is_solid, SDL_Color solid, std::uint8_t alpha) {
        const int zw = static_cast<int>(std::ceil(static_cast<float>(kScreenW) * cam_zoom));
        const int zh = static_cast<int>(std::ceil(static_cast<float>(kScreenH) * cam_zoom));
        const int max_dx = std::max(0, (zw - kScreenW) / 2);
        const int max_dy = std::max(0, (zh - kScreenH) / 2);
        const int eff_dx = std::max(-max_dx, std::min(max_dx, cam_dx));
        const int eff_dy = std::max(-max_dy, std::min(max_dy, cam_dy));
        SDL_Rect full{(kScreenW - zw) / 2 + eff_dx, (kScreenH - zh) / 2 + eff_dy, zw, zh};
        if (!is_solid && tex != nullptr) {
            SDL_SetTextureAlphaMod(tex, alpha);
            SDL_RenderCopy(renderer_, tex, nullptr, &full);
        } else {
            fill(renderer_, 0, 0, kScreenW, kScreenH, solid.r, solid.g, solid.b, alpha);
        }
    };

    fill(renderer_, 0, 0, kScreenW, kScreenH, 0, 0, 0, 255);

    if (bg_fade_active_) {
        const float t = (elapsed - bg_fade_start_) / std::max(0.05f, bg_fade_dur_);
        if (t >= 1.0f) {
            clear_prev_bg();
            if (!blackout_)
                draw_bg_layer(bg_texture_, bg_is_solid_, bg_solid_, 255);
        } else {
            const float clamped = std::max(0.f, t);
            draw_bg_layer(prev_bg_texture_, prev_bg_is_solid_, prev_bg_solid_, 255);
            draw_bg_layer(bg_texture_, bg_is_solid_, bg_solid_, static_cast<std::uint8_t>(clamped * 255.f));
        }
    } else if (!blackout_) {
        draw_bg_layer(bg_texture_, bg_is_solid_, bg_solid_, 255);
    }

    if (!blackout_ && !bg_is_solid_) {
        // Count active sprites and check if multiple characters share x=0 (stacked at center).
        int active_count = 0;
        bool all_centered = true;
        for (const CharSlot &s : chars_) {
            if (s.texture == nullptr)
                continue;
            ++active_count;
            if (std::abs(s.x) > 20)
                all_centered = false;
        }
        int visible_idx = 0;
        const float char_fade_dur = 0.24f * effects_speed_mul(textbox_prefs_.effects_speed);
        for (std::size_t i = 0; i < chars_.size();) {
            CharSlot &slot = chars_[i];
            if (slot.texture == nullptr) {
                ++i;
                continue;
            }
            std::uint8_t alpha = 255;
            if (textbox_prefs_.screen_effects && slot.fade_start >= 0.f) {
                const float ct = (elapsed - slot.fade_start) / std::max(0.06f, char_fade_dur);
                if (ct < 1.f)
                    alpha = static_cast<std::uint8_t>(std::max(0.f, ct) * 255.f);
            }
            if (slot.move_start >= 0.f) {
                const float mt = (elapsed - slot.move_start) / std::max(0.05f, slot.move_dur);
                if (mt >= 1.0f) {
                    slot.x = slot.move_to_x;
                    slot.y = slot.move_to_y;
                    slot.move_start = -1.f;
                    if (slot.leaving) {
                        SDL_DestroyTexture(slot.texture);
                        chars_.erase(chars_.begin() + static_cast<std::ptrdiff_t>(i));
                        continue;
                    }
                } else {
                    const float e = std::max(0.f, mt);
                    slot.x = slot.move_from_x + static_cast<int>((slot.move_to_x - slot.move_from_x) * e);
                    slot.y = slot.move_from_y + static_cast<int>((slot.move_to_y - slot.move_from_y) * e);
                    if (slot.leaving)
                        alpha = static_cast<std::uint8_t>((1.f - e) * 255.f);
                }
            }
            SDL_SetTextureAlphaMod(slot.texture, alpha);
            int cx = kScreenW / 2;
            if (active_count >= 2 && all_centered) {
                // Auto-distribute simultaneous sprites cleanly side-by-side instead of overlapping!
                if (active_count == 2) {
                    cx = (visible_idx == 0) ? 148 : 332;
                } else {
                    const int span = 296;
                    cx = (kScreenW - span) / 2 + (span * visible_idx) / std::max(1, active_count - 1);
                }
            } else {
                // Softly scale & clamp PC 800px offsets so extreme values (e.g. x=400) never clip off-screen.
                const int clamped_x = std::max(-320, std::min(320, slot.x));
                cx = kScreenW / 2 + (clamped_x * 145) / 320;
            }
            // Extra safety guard for wide sprites near the left/right edges when 2+ characters share the
            // stage.
            if (active_count >= 2) {
                cx = std::max(96, std::min(kScreenW - 96, cx));
            }
            // Scale sprites cohesively with active camera zoom around screen center (matches PC MoveCameraN2/Scale)
            const float sp_scale = textbox_prefs_.screen_effects ? std::max(0.75f, std::min(1.85f, cam_zoom)) : 1.0f;
            const int sc_w = static_cast<int>(std::round(slot.w * sp_scale));
            const int sc_h = static_cast<int>(std::round(slot.h * sp_scale));
            const int sc_cx = kScreenW / 2 + static_cast<int>(std::round((cx - kScreenW / 2) * sp_scale)) + cam_dx / 2;
            const int base_y = kScreenH - slot.h + slot.bottom_pad + slot.y * kScreenH / 600;
            const int dst_y = kScreenH - sc_h + static_cast<int>(std::round(slot.bottom_pad * sp_scale)) +
                              static_cast<int>(std::round((base_y - (kScreenH - slot.h + slot.bottom_pad)) * sp_scale)) +
                              cam_dy / 2;
            SDL_Rect dst{sc_cx - sc_w / 2, dst_y, sc_w, sc_h};
            SDL_RenderCopy(renderer_, slot.texture, nullptr, &dst);
            ++visible_idx;
            ++i;
        }
    }

    // Subtle @Tone atmosphere veil (incl. Totono CRT phone-video filter & sepia)
    if (tone_type_ == "monochrome") {
        fill(renderer_, 0, 0, kScreenW, kScreenH, 40, 44, 52, 86);
    } else if (tone_type_ == "sepia") {
        fill(renderer_, 0, 0, kScreenW, kScreenH, 112, 78, 38, 68);
    } else if (tone_type_ == "negative" || tone_type_ == "mono_negative") {
        fill(renderer_, 0, 0, kScreenW, kScreenH, 22, 18, 56, 108);
    }
    if (crt_active_ && textbox_prefs_.screen_effects) {
        ensure_fx_textures();
        if (fx_crt_tex_ != nullptr) {
            // Exact PC effiテレビ画面用効果フィルター.png at 80% alpha (GameFilterCrossSet Fade=800/1000, 1 draw call!)
            SDL_SetTextureAlphaMod(fx_crt_tex_, 204);
            SDL_Rect cd{0, 0, kScreenW, kScreenH};
            SDL_RenderCopy(renderer_, fx_crt_tex_, nullptr, &cd);
        } else {
            // Procedural fallback when fx_crt.png hasn't been extracted yet
            fill(renderer_, 0, 0, kScreenW, kScreenH, 8, 28, 38, 56);
            static SDL_Texture *s_crt_tex = nullptr;
            static SDL_Renderer *s_crt_ren = nullptr;
            if (s_crt_tex != nullptr && s_crt_ren != renderer_) {
                SDL_DestroyTexture(s_crt_tex);
                s_crt_tex = nullptr;
            }
            if (s_crt_tex == nullptr) {
                std::uint32_t px[kScreenH];
                for (int sy = 0; sy < kScreenH; ++sy)
                    px[sy] = ((sy & 1) == 0) ? (92u << 24) : 0u;
                s_crt_tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 1, kScreenH);
                if (s_crt_tex != nullptr) {
                    SDL_UpdateTexture(s_crt_tex, nullptr, px, 4);
                    SDL_SetTextureBlendMode(s_crt_tex, SDL_BLENDMODE_BLEND);
                    s_crt_ren = renderer_;
                }
            }
            if (s_crt_tex != nullptr) {
                SDL_Rect cd{0, 0, kScreenW, kScreenH};
                SDL_RenderCopy(renderer_, s_crt_tex, nullptr, &cd);
            }
            fill(renderer_, 0, 0, kScreenW, 4, 4, 10, 14, 150);
            fill(renderer_, 0, kScreenH - 4, kScreenW, 4, 4, 10, 14, 150);
            fill(renderer_, 0, 0, 5, kScreenH, 4, 10, 14, 130);
            fill(renderer_, kScreenW - 5, 0, 5, kScreenH, 4, 10, 14, 130);
        }
        // Subtle rolling CRT tracking sync bar (2 rects)
        const int band_y = static_cast<int>(std::fmod(elapsed * 42.f, static_cast<float>(kScreenH + 24))) - 12;
        fill(renderer_, 0, band_y, kScreenW, 5, 178, 232, 255, 18);
        fill(renderer_, 0, band_y + 2, kScreenW, 2, 225, 248, 255, 22);
    }

    // Active 4th-wall world-rewrite glitch tears (WorldReCreateNoizSet)
    if (glitch_active_ && textbox_prefs_.screen_effects) {
        std::uint32_t gd = 0xC0FFEE11u ^ (static_cast<std::uint32_t>(elapsed * 18.f) * 2654435761u);
        for (int i = 0; i < 6; ++i) {
            gd ^= gd << 13; gd ^= gd >> 17; gd ^= gd << 5;
            const int gy = static_cast<int>(gd % kScreenH);
            const int gh = 1 + static_cast<int>((gd >> 9) % 4);
            const std::uint8_t ga = static_cast<std::uint8_t>(26 + ((gd >> 16) & 0x2F));
            fill(renderer_, 0, gy, kScreenW, gh, (i & 1) ? 236 : 90, (i & 1) ? 148 : 228,
                 (i & 1) ? 196 : 244, ga);
        }
    }

    // WorldReCreateAccess negative shock pulse (1-2 draw calls)
    if (nega_flash_active_) {
        if (!textbox_prefs_.screen_effects) {
            nega_flash_active_ = false;
        } else {
            if (nega_flash_start_ < 0.f)
                nega_flash_start_ = elapsed;
            const float nt = (elapsed - nega_flash_start_) / std::max(0.15f, nega_flash_dur_);
            if (nt >= 1.0f) {
                nega_flash_active_ = false;
            } else {
                const float inv = 1.0f - std::max(0.f, nt);
                const bool strobe = (static_cast<int>(elapsed * 26.f) & 1) == 0;
                const std::uint8_t na = static_cast<std::uint8_t>(inv * (strobe ? 185.f : 115.f));
                fill(renderer_, 0, 0, kScreenW, kScreenH, strobe ? 42 : 230, strobe ? 18 : 242, strobe ? 88 : 255, na);
            }
        }
    }

    // Persistent screen veil (CreateColorSP/EX + Fade + FadeDelete blackout/whiteout lifecycle)
    if (veil_animating_) {
        if (!textbox_prefs_.screen_effects) {
            veil_cur_a_ = veil_to_a_;
            veil_animating_ = false;
        } else {
            if (veil_start_ < 0.f)
                veil_start_ = elapsed;
            const float vt = (elapsed - veil_start_) / std::max(0.05f, veil_dur_);
            if (vt >= 1.0f) {
                veil_cur_a_ = veil_to_a_;
                veil_animating_ = false;
                veil_start_ = -1.f;
            } else {
                const float u = std::max(0.f, std::min(1.f, vt));
                const float ease = u * u * (3.f - 2.f * u);
                veil_cur_a_ = veil_from_a_ + (veil_to_a_ - veil_from_a_) * ease;
            }
        }
    }
    if (veil_cur_a_ >= 1.f) {
        const std::uint8_t va = static_cast<std::uint8_t>(std::max(0.f, std::min(255.f, veil_cur_a_)));
        fill(renderer_, 0, 0, kScreenW, kScreenH, veil_color_.r, veil_color_.g, veil_color_.b, va);
    }

    if (flash_active_) {
        const float ft = (elapsed - flash_start_) / std::max(0.05f, flash_dur_);
        if (ft >= 1.0f)
            flash_active_ = false;
        else {
            const std::uint8_t fa = static_cast<std::uint8_t>((1.0f - std::max(0.f, ft)) * 220.f);
            fill(renderer_, 0, 0, kScreenW, kScreenH, flash_color_.r, flash_color_.g, flash_color_.b, fa);
        }
    }

    // Native "Now Loading..." card (runs FIRST when chained with a mosaic OP_TRANSITION!)
    if (loading_active_) {
        if (!textbox_prefs_.screen_effects) {
            loading_active_ = false;
        } else {
            if (loading_start_ < 0.f)
                loading_start_ = elapsed;
            const float lt = (elapsed - loading_start_) / std::max(0.20f, loading_dur_);
            if (lt >= 1.0f) {
                loading_active_ = false;
            } else {
                ensure_fx_textures();
                // Exact PC GameFilterIn + Wait(1000): black curtain -> 500ms fade INTO "Now Loading..." -> crisp hold
                // -> hands straight off to the 1000ms chained mosaic reveal!
                const float fade_in = (lt < 0.25f) ? (lt / 0.25f) : 1.0f;
                const float fade_out = (!trans_active_ && lt > 0.78f) ? ((1.0f - lt) / 0.22f) : 1.0f;
                const float fade_a = std::min(fade_in, fade_out);
                const std::uint8_t bg_a = static_cast<std::uint8_t>(std::max(0.f, std::min(1.f, fade_a)) * 255.f);
                fill(renderer_, 0, 0, kScreenW, kScreenH, 0, 0, 0, 255);
                if (fx_loading_tex_ != nullptr) {
                    // Exact PC efgaゲーム画面ロード.png (1 draw call on PSP!)
                    SDL_SetTextureAlphaMod(fx_loading_tex_, bg_a);
                    SDL_Rect full{0, 0, kScreenW, kScreenH};
                    SDL_RenderCopy(renderer_, fx_loading_tex_, nullptr, &full);
                } else {
                    fill(renderer_, 0, 0, kScreenW, kScreenH, 0, 0, 0, bg_a);
                    const int rcx = 166;
                    const int rcy = kScreenH / 2;
                    const int rad_out = 26;
                    const int rad_in = 16;
                    const int head = static_cast<int>(elapsed * 10.f) % 12;
                    for (int s = 0; s < 12; ++s) {
                        const int dist = (head - s + 12) % 12;
                        const float intensity = (dist == 0) ? 1.0f : std::max(0.20f, 1.0f - static_cast<float>(dist) * 0.11f);
                        const std::uint8_t a = static_cast<std::uint8_t>(intensity * fade_a * 248.f);
                        const float a0 = static_cast<float>(s) * (6.2831853f / 12.f);
                        const float x0 = rcx + std::cos(a0) * rad_in;
                        const float y0 = rcy + std::sin(a0) * rad_in;
                        const float x1 = rcx + std::cos(a0) * rad_out;
                        const float y1 = rcy + std::sin(a0) * rad_out;
                        SDL_SetRenderDrawColor(renderer_, 33, 146, 178, static_cast<std::uint8_t>(a * 0.65f));
                        SDL_RenderDrawLine(renderer_, static_cast<int>(x0), static_cast<int>(y0),
                                           static_cast<int>(x1), static_cast<int>(y1));
                        fill(renderer_, static_cast<int>((x0 + x1) * 0.5f) - 2,
                             static_cast<int>((y0 + y1) * 0.5f) - 2, 5, 5, 198, 242, 252, a);
                    }
                    SoftText &lst = soft_text();
                    lst.draw(208, rcy - 10, "Now Loading...", {33, 146, 178, static_cast<std::uint8_t>(bg_a * 0.72f)},
                             18, FontKind::Title);
                    lst.draw(207, rcy - 11, "Now Loading...", {232, 248, 255, bg_a}, 18, FontKind::Title);
                }
                return;
            }
        }
    }

    // GPU-cached mask-wipe transitions (OP_TRANSITION — 1-2 draw calls, 60fps on PSP!)
    if (trans_active_) {
        if (!textbox_prefs_.screen_effects) {
            trans_active_ = false;
        } else {
            if (trans_start_ < 0.f)
                trans_start_ = elapsed;
            const float tt = (elapsed - trans_start_) / std::max(0.12f, trans_dur_);
            if (tt >= 1.0f) {
                trans_active_ = false;
            } else {
                const float u = std::max(0.f, std::min(1.f, tt));
                const float inv = 1.0f - u;
                const float ease = inv * inv;
                if (trans_kind_ == "eyelid_close") {
                    const float c_ease = u * u;
                    const int lid_h = static_cast<int>((kScreenH / 2 + 2) * c_ease);
                    fill(renderer_, 0, 0, kScreenW, lid_h, 0, 0, 0, 255);
                    fill(renderer_, 0, kScreenH - lid_h, kScreenW, lid_h, 0, 0, 0, 255);
                    // Bright CRT horizontal collapse flash seam
                    const std::uint8_t sa = static_cast<std::uint8_t>(u * 210.f);
                    fill(renderer_, 0, lid_h - 1, kScreenW, 2, 224, 246, 255, sa);
                    fill(renderer_, 0, kScreenH - lid_h - 1, kScreenW, 2, 224, 246, 255, sa);
                } else if (trans_kind_ == "eyelid" || trans_kind_ == "eyelid_open") {
                    const int lid_h = static_cast<int>((kScreenH / 2 + 2) * ease);
                    fill(renderer_, 0, 0, kScreenW, lid_h, 0, 0, 0, 255);
                    fill(renderer_, 0, kScreenH - lid_h, kScreenW, lid_h, 0, 0, 0, 255);
                    const std::uint8_t sa = static_cast<std::uint8_t>(ease * 210.f);
                    fill(renderer_, 0, lid_h, kScreenW, 2, 224, 246, 255, sa);
                    fill(renderer_, 0, kScreenH - lid_h - 2, kScreenW, 2, 224, 246, 255, sa);
                } else if (trans_kind_ == "circle") {
                    // Cached 60x34 smooth circular iris mask (1 draw call!)
                    constexpr int kCW = 60, kCH = 34;
                    static SDL_Texture *s_circ_tex = nullptr;
                    static SDL_Renderer *s_circ_ren = nullptr;
                    if (s_circ_tex != nullptr && s_circ_ren != renderer_) {
                        SDL_DestroyTexture(s_circ_tex);
                        s_circ_tex = nullptr;
                    }
                    if (s_circ_tex == nullptr) {
                        s_circ_tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                                       kCW, kCH);
                        if (s_circ_tex != nullptr) {
                            SDL_SetTextureBlendMode(s_circ_tex, SDL_BLENDMODE_BLEND);
                            s_circ_ren = renderer_;
                        }
                    }
                    if (s_circ_tex != nullptr) {
                        void *pixels = nullptr;
                        int pitch = 0;
                        if (SDL_LockTexture(s_circ_tex, nullptr, &pixels, &pitch) == 0) {
                            const float open_r = (1.0f - ease) * 1.18f;
                            for (int cy = 0; cy < kCH; ++cy) {
                                auto *row = reinterpret_cast<std::uint32_t *>(
                                    static_cast<std::uint8_t *>(pixels) + cy * pitch);
                                const float dy = (cy + 0.5f - kCH * 0.5f) / (kCH * 0.5f);
                                for (int cx = 0; cx < kCW; ++cx) {
                                    const float dx = (cx + 0.5f - kCW * 0.5f) / (kCW * 0.5f);
                                    const float d = std::sqrt(dx * dx + dy * dy);
                                    const float edge = std::max(0.f, std::min(1.f, (d - open_r) * 7.0f));
                                    const std::uint8_t a = static_cast<std::uint8_t>(edge * 255.f);
                                    row[cx] = (static_cast<std::uint32_t>(a) << 24);
                                }
                            }
                            SDL_UnlockTexture(s_circ_tex);
                        }
                        SDL_Rect dst{0, 0, kScreenW, kScreenH};
                        SDL_RenderCopy(renderer_, s_circ_tex, nullptr, &dst);
                    }
                } else if (trans_kind_ == "noise") {
                    std::uint32_t sd = 0x51F73Au ^ (static_cast<std::uint32_t>(elapsed * 30.f) * 2654435761u);
                    const std::uint8_t a = static_cast<std::uint8_t>(ease * 220.f);
                    for (int i = 0; i < 12; ++i) {
                        sd ^= sd << 13; sd ^= sd >> 17; sd ^= sd << 5;
                        const int ry = static_cast<int>(sd % kScreenH);
                        const int rh = 3 + static_cast<int>((sd >> 9) % 10);
                        fill(renderer_, 0, ry, kScreenW, rh, (i & 1) ? 210 : 12, (i & 1) ? 225 : 14,
                             (i & 1) ? 235 : 18, a);
                    }
                    fill(renderer_, 0, 0, kScreenW, kScreenH, 8, 12, 16, static_cast<std::uint8_t>(ease * 115.f));
                } else if (trans_kind_ == "mosaic") {
                    // Progressive blocky mosaic dissolve matching PC zzex_mosaic_01_00_1 (30x17 texture = 1 draw call!)
                    constexpr int kMW = 30, kMH = 17;
                    static SDL_Texture *s_mos_tex = nullptr;
                    static SDL_Renderer *s_mos_ren = nullptr;
                    static std::uint8_t s_mos_thr[kMW * kMH];
                    static bool s_mos_init = false;
                    if (!s_mos_init) {
                        std::uint32_t h = 0x2F6E2B1u;
                        for (int idx = 0; idx < kMW * kMH; ++idx) {
                            h ^= h << 13; h ^= h >> 17; h ^= h << 5;
                            s_mos_thr[idx] = static_cast<std::uint8_t>(h & 0xFFu);
                        }
                        s_mos_init = true;
                    }
                    if (s_mos_tex != nullptr && s_mos_ren != renderer_) {
                        SDL_DestroyTexture(s_mos_tex);
                        s_mos_tex = nullptr;
                    }
                    if (s_mos_tex == nullptr) {
                        s_mos_tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                                      kMW, kMH);
                        if (s_mos_tex != nullptr) {
                            SDL_SetTextureBlendMode(s_mos_tex, SDL_BLENDMODE_BLEND);
                            SDL_SetTextureScaleMode(s_mos_tex, SDL_ScaleModeNearest);
                            s_mos_ren = renderer_;
                        }
                    }
                    if (s_mos_tex != nullptr) {
                        void *pixels = nullptr;
                        int pitch = 0;
                        if (SDL_LockTexture(s_mos_tex, nullptr, &pixels, &pitch) == 0) {
                            const float thresh = u * 1.15f;
                            for (int my = 0; my < kMH; ++my) {
                                auto *row = reinterpret_cast<std::uint32_t *>(
                                    static_cast<std::uint8_t *>(pixels) + my * pitch);
                                for (int mx = 0; mx < kMW; ++mx) {
                                    const float cell = static_cast<float>(s_mos_thr[my * kMW + mx]) / 255.f;
                                    const float alpha_f = std::max(0.f, std::min(1.f, (cell - thresh + 0.25f) * 4.0f));
                                    const std::uint8_t a = static_cast<std::uint8_t>(alpha_f * 245.f);
                                    // Subtle cyan-tinted block edge as each tile dissolves
                                    const std::uint32_t rgb = (alpha_f > 0.1f && alpha_f < 0.7f) ? 0x00163848u : 0x00000000u;
                                    row[mx] = (static_cast<std::uint32_t>(a) << 24) | rgb;
                                }
                            }
                            SDL_UnlockTexture(s_mos_tex);
                        }
                        SDL_Rect dst{0, 0, kScreenW, kScreenH};
                        SDL_RenderCopy(renderer_, s_mos_tex, nullptr, &dst);
                    }
                } else if (trans_kind_ == "slide_u" || trans_kind_ == "slide_d") {
                    constexpr int kFE = 24;
                    static SDL_Texture *s_fe_v = nullptr;
                    static SDL_Renderer *s_fe_vr = nullptr;
                    if (s_fe_v != nullptr && s_fe_vr != renderer_) {
                        SDL_DestroyTexture(s_fe_v);
                        s_fe_v = nullptr;
                    }
                    if (s_fe_v == nullptr) {
                        std::uint32_t px[kFE];
                        for (int k = 0; k < kFE; ++k) {
                            const float ft = static_cast<float>(k) / static_cast<float>(kFE - 1);
                            const std::uint8_t fa = static_cast<std::uint8_t>((1.f - ft * ft * (3.f - 2.f * ft)) * 250.f);
                            px[k] = static_cast<std::uint32_t>(fa) << 24;
                        }
                        s_fe_v = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 1, kFE);
                        if (s_fe_v != nullptr) {
                            SDL_UpdateTexture(s_fe_v, nullptr, px, 4);
                            SDL_SetTextureBlendMode(s_fe_v, SDL_BLENDMODE_BLEND);
                            SDL_SetTextureScaleMode(s_fe_v, SDL_ScaleModeNearest);
                            s_fe_vr = renderer_;
                        }
                    }
                    const int sh = static_cast<int>(kScreenH * ease);
                    if (trans_kind_ == "slide_d") {
                        fill(renderer_, 0, 0, kScreenW, sh, 0, 0, 0, 250);
                        if (s_fe_v != nullptr) {
                            SDL_Rect er{0, sh, kScreenW, kFE};
                            SDL_RenderCopy(renderer_, s_fe_v, nullptr, &er);
                        }
                    } else {
                        fill(renderer_, 0, kScreenH - sh, kScreenW, sh, 0, 0, 0, 250);
                        if (s_fe_v != nullptr) {
                            SDL_Rect er{0, kScreenH - sh - kFE, kScreenW, kFE};
                            SDL_RenderCopyEx(renderer_, s_fe_v, nullptr, &er, 0.0, nullptr, SDL_FLIP_VERTICAL);
                        }
                    }
                } else {
                    constexpr int kFE = 28;
                    static SDL_Texture *s_fe_h = nullptr;
                    static SDL_Renderer *s_fe_hr = nullptr;
                    if (s_fe_h != nullptr && s_fe_hr != renderer_) {
                        SDL_DestroyTexture(s_fe_h);
                        s_fe_h = nullptr;
                    }
                    if (s_fe_h == nullptr) {
                        std::uint32_t px[kFE];
                        for (int k = 0; k < kFE; ++k) {
                            const float ft = static_cast<float>(k) / static_cast<float>(kFE - 1);
                            const std::uint8_t fa = static_cast<std::uint8_t>((1.f - ft * ft * (3.f - 2.f * ft)) * 250.f);
                            px[k] = static_cast<std::uint32_t>(fa) << 24;
                        }
                        s_fe_h = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, kFE, 1);
                        if (s_fe_h != nullptr) {
                            SDL_UpdateTexture(s_fe_h, nullptr, px, kFE * 4);
                            SDL_SetTextureBlendMode(s_fe_h, SDL_BLENDMODE_BLEND);
                            SDL_SetTextureScaleMode(s_fe_h, SDL_ScaleModeNearest);
                            s_fe_hr = renderer_;
                        }
                    }
                    const int sw = static_cast<int>(kScreenW * ease);
                    if (trans_kind_ == "slide_r") {
                        fill(renderer_, 0, 0, sw, kScreenH, 0, 0, 0, 250);
                        if (s_fe_h != nullptr) {
                            SDL_Rect er{sw, 0, kFE, kScreenH};
                            SDL_RenderCopy(renderer_, s_fe_h, nullptr, &er);
                        }
                    } else {
                        fill(renderer_, kScreenW - sw, 0, sw, kScreenH, 0, 0, 0, 250);
                        if (s_fe_h != nullptr) {
                            SDL_Rect er{kScreenW - sw - kFE, 0, kFE, kScreenH};
                            SDL_RenderCopyEx(renderer_, s_fe_h, nullptr, &er, 0.0, nullptr, SDL_FLIP_HORIZONTAL);
                        }
                    }
                }
            }
        }
    }

    if (phone_open_) {
        render_phone(elapsed);
        return;
    }

    if (backlog_open_) {
        render_backlog();
        return;
    }

    if (choosing_) {
        render_choices(elapsed);
        return;
    }

    // Fast-forward Skip Mode stepping (frozen when paused)
    if (!paused && skip_mode_ && waiting_ && !choosing_ && !backlog_open_) {
        if (elapsed - last_skip_step_ >= 0.06f) {
            last_skip_step_ = elapsed;
            waiting_ = false;
            run_until_pause();
        }
    }

    if (ui_hidden_)
        return;

    // Typewriter reveal (optionally synced to live voice line duration) & Auto Mode progression
    std::size_t vis_chars = line_.size();
    float cps = text_speed_cps(textbox_prefs_.text_speed);
    if (textbox_prefs_.voice_sync && last_voice_dur_sec_ > 0.25f && !line_.empty() && cps > 0.f &&
        !skip_mode_) {
        cps = std::max(14.f, static_cast<float>(line_.size()) / (last_voice_dur_sec_ * 0.90f));
    }
    if (!paused && waiting_ && !line_fully_shown_ && cps > 0.f) {
        if (line_start_elapsed_ < 0.f)
            line_start_elapsed_ = elapsed;
        const float dt = std::max(0.f, elapsed - line_start_elapsed_);
        const std::size_t calc = std::max<std::size_t>(1u, static_cast<std::size_t>(dt * cps));
        if (calc >= line_.size()) {
            line_fully_shown_ = true;
            line_done_elapsed_ = elapsed;
        } else {
            vis_chars = calc;
        }
    } else if (!paused && waiting_ && line_fully_shown_ && line_done_elapsed_ < 0.f) {
        line_done_elapsed_ = elapsed;
    }

    // Auto Mode: always works when toggled with START (even if Settings auto_speed is 0/default -> 2.6s),
    // and waits for active voice lines to finish before starting the reading pause!
    const float raw_auto = auto_mode_delay_sec(textbox_prefs_.auto_speed);
    const float auto_delay = auto_mode_ ? (raw_auto > 0.f ? raw_auto : 2.6f) : raw_auto;
    if (!paused && auto_mode_ && auto_delay > 0.f && waiting_ && line_fully_shown_ && !choosing_ &&
        !backlog_open_) {
        if (textbox_prefs_.auto_wait_voice && is_voice_playing()) {
            // Keep resetting the post-voice pause clock until the voice line finishes speaking.
            line_done_elapsed_ = elapsed;
        } else if (elapsed - line_done_elapsed_ >= auto_delay) {
            waiting_ = false;
            run_until_pause();
            // Prevent 1-frame flash of the new line using the previous line's vis_chars.
            vis_chars = line_fully_shown_ ? line_.size() : 0u;
            if (++lines_since_autosave_ >= 10) {
                lines_since_autosave_ = 0;
                save_progress();
            }
        }
    }

    const UiTheme &theme = (active_theme_ != nullptr)
                               ? *active_theme_
                               : get_theme(light_theme_ ? ThemeId::SoraSky8Bit : ThemeId::NightRabbit);
    const bool in_transition = (bg_fade_active_ || trans_active_ || loading_active_ || (veil_animating_ && veil_cur_a_ > 90.f));
    if (!in_transition) {
        g_totono_retro_box = (retro_box_active_ || tone_type_ == "retro");
        draw_styled_textbox(renderer_, theme, textbox_prefs_, speaker_, line_, elapsed,
                            waiting_ && line_fully_shown_, ended_, vis_chars);
        g_totono_retro_box = false;
        render_quick_bar(theme);
    }

    // Top-right translucent status pill (scenario + Auto/Skip + Log)
    SoftText &st = soft_text();
    if (textbox_prefs_.show_status_pill) {
        const TextBoxPalette pal = resolve_textbox_palette(theme, textbox_prefs_);
        const Rgba pill_bg = pal.dark_bg ? Rgba{10, 16, 28, 206} : Rgba{252, 253, 255, 206};
        const Rgba pill_out = pal.dark_bg ? Rgba{112, 196, 255, 180} : Rgba{120, 158, 224, 180};
        const Rgba muted_c = pal.dark_bg ? Rgba{182, 214, 244, 255} : Rgba{94, 110, 148, 255};
        const bool show_auto = (auto_mode_ && auto_delay > 0.f);
        const int pw = (show_auto || skip_mode_) ? 166 : 124;
        ui_fill_round_rect(renderer_, kScreenW - pw - 10, 6, pw, 18, 9, pill_bg);
        ui_stroke_round_rect(renderer_, kScreenW - pw - 10, 6, pw, 18, 9, pill_out);
        std::string pill_sc = current_scenario_;
        if (pill_sc.size() > 10u)
            pill_sc = pill_sc.substr(0, 9u) + "..";
        st.draw(kScreenW - pw, 9, pill_sc, muted_c, 10, FontKind::Body);
        if (skip_mode_)
            st.draw(kScreenW - 88, 9, "Skip", pal.accent, 10, FontKind::Body);
        else if (show_auto)
            st.draw(kScreenW - 88, 9, "Auto", pal.accent, 10, FontKind::Body);
        st.draw(kScreenW - 50, 9, "Log", pal.accent, 10, FontKind::Body);
    }

    // Soft floating toast notification (Q.Save / Q.Load / Rollback / Skip stop)
    if (!toast_msg_.empty() && elapsed < toast_until_) {
        const int tw = std::max(108, st.measure_width(toast_msg_, 10, FontKind::Body) + 26);
        ui_fill_round_rect(renderer_, 14, 8, tw, 20, 10, {36, 136, 102, 228});
        st.draw_center(14 + tw / 2, 11, toast_msg_, {255, 255, 255, 255}, 10, FontKind::Body);
    }
}


} // namespace lr
