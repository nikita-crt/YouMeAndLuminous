#pragma once
// Soft TrueType font cache (SDL2_ttf), crisp PlayStation button icon glyphs, and
// late-2000s anime VN rounded/lace UI primitives for Luminous Rabbit (PSP 480x272 & host).
// Contains zero copyrighted assets.

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace lr {

struct Rgba {
    std::uint8_t r, g, b, a;
};

enum class FontKind {
    Body = 0,   // Open Sans Regular (soft, airy reading)
    Title = 1,  // Bitstream Vera Serif (delicate late-2000s VN heading)
    Light = 2,  // Open Sans Light (ethereal, fragile)
    Italic = 3, // Open Sans Italic (melancholic, poetic)
};

enum class ButtonIcon {
    Cross = 0,
    Circle = 1,
    Square = 2,
    Triangle = 3,
    L = 4,
    R = 5,
    LR = 6,
    Start = 7,
    Select = 8,
    Dpad = 9,
    Arrows = 10,
};

struct PromptItem {
    ButtonIcon icon;
    const char *label;
};

struct TextCacheKey {
    std::string text;
    int size;
    FontKind kind;

    bool operator<(const TextCacheKey &o) const {
        if (kind != o.kind)
            return kind < o.kind;
        if (size != o.size)
            return size < o.size;
        return text < o.text;
    }
};

struct WrapCacheEntry {
    std::string text;
    int max_w{};
    int size{};
    FontKind kind{FontKind::Body};
    std::vector<std::string> lines;
    std::uint32_t last_frame{};
};

struct CachedGlyph {
    SDL_Texture *tex{};
    int w{};
    int h{};
    std::uint32_t last_frame{};
};

class SoftText {
  public:
    SoftText();
    ~SoftText();

    bool init(SDL_Renderer *renderer);
    void shutdown();
    void begin_frame();
    void clear_cache();
    void set_gui_font(FontKind body_kind, int size_delta, bool apply_to_titles = false);
    void set_bypass_gui_font(bool bypass) { bypass_gui_font_ = bypass; }
    [[nodiscard]] int gui_size_delta() const {
        return gui_size_delta_;
    }
    [[nodiscard]] FontKind gui_body_kind() const {
        return gui_body_kind_;
    }

    [[nodiscard]] bool ready() const {
        return ready_;
    }

    int measure_width(const std::string &text, int size, FontKind kind = FontKind::Body);
    void draw(int x, int y, const std::string &text, Rgba col, int size = 11, FontKind kind = FontKind::Body);
    void draw_clipped(int x, int y, const std::string &text, Rgba col, int clip_w, int size = 11,
                      FontKind kind = FontKind::Body);
    void draw_shadow(int x, int y, const std::string &text, Rgba col, Rgba shadow, int size = 11,
                     FontKind kind = FontKind::Body);
    void draw_shadow_clipped(int x, int y, const std::string &text, Rgba col, Rgba shadow, int clip_w,
                             int size = 11, FontKind kind = FontKind::Body);
    void draw_outlined(int x, int y, const std::string &text, Rgba col, Rgba outline, int size = 11,
                       FontKind kind = FontKind::Body);
    void draw_outlined_clipped(int x, int y, const std::string &text, Rgba col, Rgba outline, int clip_w,
                               int size = 11, FontKind kind = FontKind::Body);
    void draw_center(int cx, int y, const std::string &text, Rgba col, int size = 11,
                     FontKind kind = FontKind::Body);

    std::vector<std::string> wrap_px(const std::string &text, int max_w, int size = 11,
                                     FontKind kind = FontKind::Body);

  private:
    TTF_Font *get_font(int size, FontKind kind);
    const CachedGlyph *get_cached(const std::string &text, int size, FontKind kind);
    [[nodiscard]] int eff_size(int base_size) const;
    [[nodiscard]] FontKind eff_kind(FontKind requested) const;

    SDL_Renderer *renderer_{};
    bool ready_{};
    FontKind gui_body_kind_{FontKind::Body};
    int gui_size_delta_{0};
    bool gui_apply_titles_{false};
    bool bypass_gui_font_{false};
    std::uint32_t frame_tick_{1};
    std::map<std::pair<int, FontKind>, TTF_Font *> fonts_;
    std::map<TextCacheKey, CachedGlyph> cache_;
    std::vector<WrapCacheEntry> wrap_cache_;
    std::vector<SDL_Texture *> pending_destroy_;
};

// Shared global soft text instance owned by main() (available to Theme, MusicPlayer, and VnEngine).
SoftText &soft_text();

// Smooth rounded & delicate late-2000s anime VN / lolita lace primitives.
void ui_fill(SDL_Renderer *r, int x, int y, int w, int h, Rgba c);
void ui_fill_circle(SDL_Renderer *r, int cx, int cy, int rad, Rgba c);
void ui_stroke_circle(SDL_Renderer *r, int cx, int cy, int rad, Rgba c);
void ui_fill_round_rect(SDL_Renderer *r, int x, int y, int w, int h, int rad, Rgba c);
void ui_stroke_round_rect(SDL_Renderer *r, int x, int y, int w, int h, int rad, Rgba c);
void ui_draw_diamond(SDL_Renderer *r, int cx, int cy, int rad, Rgba c);
void ui_draw_ribbon_bow(SDL_Renderer *r, int cx, int cy, Rgba wing, Rgba center);
void ui_draw_lace_divider(SDL_Renderer *r, int x, int y, int w, Rgba line_col, Rgba pearl_col);
void ui_draw_double_card(SDL_Renderer *r, int x, int y, int w, int h, int rad, Rgba bg, Rgba outer,
                         Rgba inner, Rgba shadow);

// Crisp miniature PlayStation / PSP button glyphs and centered prompt bars.
int ui_btn_icon_width(ButtonIcon icon);
int ui_draw_btn_icon(SDL_Renderer *r, int x, int cy, ButtonIcon icon);
int ui_measure_prompt_bar(const std::vector<PromptItem> &items, int font_size = 10, int item_gap = 12);
void ui_draw_prompt_bar(SDL_Renderer *r, int x, int cy, const std::vector<PromptItem> &items, Rgba text_col,
                        int font_size = 10, int item_gap = 12);
void ui_draw_prompt_bar_center(SDL_Renderer *r, int cx, int cy, const std::vector<PromptItem> &items,
                               Rgba text_col, int font_size = 10, int item_gap = 12);

} // namespace lr
