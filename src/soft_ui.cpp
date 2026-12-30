#include "soft_ui.hpp"

#include "fonts_embedded.h"

#include <algorithm>
#include <cmath>

namespace lr {
namespace {

#ifdef __PSP__
constexpr std::size_t kMaxCacheEntries = 48;
#else
constexpr std::size_t kMaxCacheEntries = 180;
#endif
constexpr std::size_t kMaxWrapCacheEntries = 16;

void set_col(SDL_Renderer *r, Rgba c) {
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
}

} // namespace

SoftText &soft_text() {
    static SoftText instance;
    return instance;
}

SoftText::SoftText() = default;
SoftText::~SoftText() {
    shutdown();
}

bool SoftText::init(SDL_Renderer *renderer) {
    renderer_ = renderer;
    if (TTF_WasInit() == 0 && TTF_Init() != 0) {
        ready_ = false;
        return false;
    }
    ready_ = true;
    // Warm common sizes so the very first frame renders instantaneously.
    get_font(10, FontKind::Body);
    get_font(11, FontKind::Body);
    get_font(12, FontKind::Body);
    get_font(19, FontKind::Title);
    return true;
}

void SoftText::begin_frame() {
    ++frame_tick_;
    // Safe point right after SDL_RenderPresent(): flush deferred texture frees so PSP GU
    // never samples a destroyed glyph mid-frame.
    for (SDL_Texture *tex : pending_destroy_) {
        if (tex != nullptr)
            SDL_DestroyTexture(tex);
    }
    pending_destroy_.clear();
}

void SoftText::clear_cache() {
    for (auto &kv : cache_) {
        if (kv.second.tex != nullptr)
            SDL_DestroyTexture(kv.second.tex);
    }
    cache_.clear();
    wrap_cache_.clear();
    for (SDL_Texture *tex : pending_destroy_) {
        if (tex != nullptr)
            SDL_DestroyTexture(tex);
    }
    pending_destroy_.clear();
}

void SoftText::set_gui_font(FontKind body_kind, int size_delta, bool apply_to_titles) {
    size_delta = std::max(0, std::min(4, size_delta));
    if (gui_body_kind_ == body_kind && gui_size_delta_ == size_delta &&
        gui_apply_titles_ == apply_to_titles) {
        return;
    }
    gui_body_kind_ = body_kind;
    gui_size_delta_ = size_delta;
    gui_apply_titles_ = apply_to_titles;
    clear_cache();
}

int SoftText::eff_size(int base_size) const {
    return std::max(8, std::min(22, base_size + gui_size_delta_));
}

FontKind SoftText::eff_kind(FontKind requested) const {
    if (bypass_gui_font_)
        return requested;
    if (requested == FontKind::Title)
        return gui_apply_titles_ ? gui_body_kind_ : FontKind::Title;
    if (requested == FontKind::Body)
        return gui_body_kind_;
    return requested;
}

void SoftText::shutdown() {
    clear_cache();
    for (auto &kv : fonts_) {
        if (kv.second != nullptr)
            TTF_CloseFont(kv.second);
    }
    fonts_.clear();
    if (ready_) {
        if (TTF_WasInit() != 0)
            TTF_Quit();
        ready_ = false;
    }
    renderer_ = nullptr;
}

TTF_Font *SoftText::get_font(int size, FontKind kind) {
    if (!ready_)
        return nullptr;
    const auto key = std::make_pair(size, kind);
    auto it = fonts_.find(key);
    if (it != fonts_.end())
        return it->second;

    const void *mem = nullptr;
    int mem_sz = 0;
    switch (kind) {
    case FontKind::Title:
        mem = kSoftTitleFontData;
        mem_sz = static_cast<int>(kSoftTitleFontSize);
        break;
    case FontKind::Light:
        mem = kSoftLightFontData;
        mem_sz = static_cast<int>(kSoftLightFontSize);
        break;
    case FontKind::Italic:
        mem = kSoftItalicFontData;
        mem_sz = static_cast<int>(kSoftItalicFontSize);
        break;
    case FontKind::Body:
    default:
        mem = kSoftBodyFontData;
        mem_sz = static_cast<int>(kSoftBodyFontSize);
        break;
    }
    SDL_RWops *rw = SDL_RWFromConstMem(mem, mem_sz);
    if (rw == nullptr)
        return nullptr;
    TTF_Font *font = TTF_OpenFontRW(rw, 1, size);
    if (font != nullptr) {
        TTF_SetFontHinting(font, TTF_HINTING_NORMAL);
        fonts_[key] = font;
    }
    return font;
}

const CachedGlyph *SoftText::get_cached(const std::string &text, int size, FontKind kind) {
    if (!ready_ || renderer_ == nullptr || text.empty())
        return nullptr;
    TextCacheKey key{text, size, kind};
    auto it = cache_.find(key);
    if (it != cache_.end()) {
        it->second.last_frame = frame_tick_;
        return &it->second;
    }

    if (cache_.size() >= kMaxCacheEntries) {
        // Evict only truly stale (LRU, NOT drawn in current frame) glyphs and defer GPU free
        // until the next begin_frame() — eliminates PSP GU mid-frame visual glitches!
        std::size_t evicted = 0;
        for (auto vit = cache_.begin(); vit != cache_.end() && evicted < 16u;) {
            if (vit->second.last_frame < frame_tick_) {
                if (vit->second.tex != nullptr)
                    pending_destroy_.push_back(vit->second.tex);
                vit = cache_.erase(vit);
                ++evicted;
            } else {
                ++vit;
            }
        }
    }

    TTF_Font *font = get_font(size, kind);
    if (font == nullptr)
        return nullptr;
    // Render pure white once and tint via hardware SDL_SetTextureColorMod/AlphaMod at draw time:
    // halves VRAM usage on outlined/shadowed dialogue and stops fading alpha from thrashing cache.
    const SDL_Color sc{255, 255, 255, 255};
    SDL_Surface *surf = TTF_RenderUTF8_Blended(font, text.c_str(), sc);
    if (surf == nullptr)
        return nullptr;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(renderer_, surf);
    if (tex == nullptr) {
        SDL_FreeSurface(surf);
        return nullptr;
    }
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    CachedGlyph g{tex, surf->w, surf->h, frame_tick_};
    SDL_FreeSurface(surf);
    auto inserted = cache_.emplace(std::move(key), g);
    return &inserted.first->second;
}

int SoftText::measure_width(const std::string &text, int size, FontKind kind) {
    const int s = eff_size(size);
    const FontKind k = eff_kind(kind);
    if (!ready_ || text.empty())
        return static_cast<int>(text.size()) * (s * 6 / 10);
    TTF_Font *font = get_font(s, k);
    if (font == nullptr)
        return 0;
    int w = 0, h = 0;
    if (TTF_SizeUTF8(font, text.c_str(), &w, &h) != 0)
        return 0;
    return w;
}

void SoftText::draw(int x, int y, const std::string &text, Rgba col, int size, FontKind kind) {
    if (col.a == 0)
        return;
    const CachedGlyph *g = get_cached(text, eff_size(size), eff_kind(kind));
    if (g == nullptr || g->tex == nullptr)
        return;
    SDL_SetTextureColorMod(g->tex, col.r, col.g, col.b);
    SDL_SetTextureAlphaMod(g->tex, col.a);
    SDL_Rect dst{x, y, g->w, g->h};
    SDL_RenderCopy(renderer_, g->tex, nullptr, &dst);
}

void SoftText::draw_clipped(int x, int y, const std::string &text, Rgba col, int clip_w, int size,
                            FontKind kind) {
    if (clip_w <= 0 || col.a == 0)
        return;
    const CachedGlyph *g = get_cached(text, eff_size(size), eff_kind(kind));
    if (g == nullptr || g->tex == nullptr)
        return;
    SDL_SetTextureColorMod(g->tex, col.r, col.g, col.b);
    SDL_SetTextureAlphaMod(g->tex, col.a);
    const int cw = std::min(g->w, clip_w);
    SDL_Rect src{0, 0, cw, g->h};
    SDL_Rect dst{x, y, cw, g->h};
    SDL_RenderCopy(renderer_, g->tex, &src, &dst);
}

void SoftText::draw_shadow(int x, int y, const std::string &text, Rgba col, Rgba shadow, int size,
                           FontKind kind) {
    if (shadow.a > 0)
        draw(x + 1, y + 1, text, shadow, size, kind);
    draw(x, y, text, col, size, kind);
}

void SoftText::draw_shadow_clipped(int x, int y, const std::string &text, Rgba col, Rgba shadow, int clip_w,
                                   int size, FontKind kind) {
    if (clip_w <= 0)
        return;
    if (shadow.a > 0)
        draw_clipped(x + 1, y + 1, text, shadow, clip_w, size, kind);
    draw_clipped(x, y, text, col, clip_w, size, kind);
}

void SoftText::draw_outlined(int x, int y, const std::string &text, Rgba col, Rgba outline, int size,
                             FontKind kind) {
    if (outline.a > 0) {
        draw(x - 1, y, text, outline, size, kind);
        draw(x + 1, y, text, outline, size, kind);
        draw(x, y - 1, text, outline, size, kind);
        draw(x, y + 1, text, outline, size, kind);
        draw(x + 1, y + 1, text, outline, size, kind);
    }
    draw(x, y, text, col, size, kind);
}

void SoftText::draw_outlined_clipped(int x, int y, const std::string &text, Rgba col, Rgba outline,
                                     int clip_w, int size, FontKind kind) {
    if (clip_w <= 0)
        return;
    if (outline.a > 0) {
        draw_clipped(x - 1, y, text, outline, clip_w, size, kind);
        draw_clipped(x + 1, y, text, outline, clip_w, size, kind);
        draw_clipped(x, y - 1, text, outline, clip_w, size, kind);
        draw_clipped(x, y + 1, text, outline, clip_w, size, kind);
        draw_clipped(x + 1, y + 1, text, outline, clip_w, size, kind);
    }
    draw_clipped(x, y, text, col, clip_w, size, kind);
}

void SoftText::draw_center(int cx, int y, const std::string &text, Rgba col, int size, FontKind kind) {
    const int w = measure_width(text, size, kind);
    draw(cx - w / 2, y, text, col, size, kind);
}

std::vector<std::string> SoftText::wrap_px(const std::string &text, int max_w, int size, FontKind kind) {
    const int es = eff_size(size);
    const FontKind ek = eff_kind(kind);
    for (WrapCacheEntry &entry : wrap_cache_) {
        if (entry.max_w == max_w && entry.size == es && entry.kind == ek && entry.text == text) {
            entry.last_frame = frame_tick_;
            return entry.lines;
        }
    }

    std::vector<std::string> lines;
    std::string cur;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && text[i] == ' ')
            ++i;
        if (i >= text.size())
            break;
        std::size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\n')
            ++j;
        const std::string word = text.substr(i, j - i);
        auto push_long_word = [&](const std::string &w) {
            std::size_t pos = 0;
            while (pos < w.size()) {
                std::size_t end = pos;
                std::size_t last_fit = pos;
                while (end < w.size()) {
                    std::size_t next = end + 1;
                    while (next < w.size() && (static_cast<unsigned char>(w[next]) & 0xC0u) == 0x80u)
                        ++next;
                    if (measure_width(w.substr(pos, next - pos), size, kind) <= max_w) {
                        last_fit = next;
                        end = next;
                    } else {
                        break;
                    }
                }
                if (last_fit == pos) {
                    std::size_t next = pos + 1;
                    while (next < w.size() && (static_cast<unsigned char>(w[next]) & 0xC0u) == 0x80u)
                        ++next;
                    last_fit = next;
                }
                if (last_fit < w.size()) {
                    lines.push_back(w.substr(pos, last_fit - pos));
                    pos = last_fit;
                } else {
                    cur = w.substr(pos, last_fit - pos);
                    break;
                }
            }
        };
        if (cur.empty()) {
            if (max_w > 0 && measure_width(word, size, kind) > max_w)
                push_long_word(word);
            else
                cur = word;
        } else {
            const std::string candidate = cur + " " + word;
            if (measure_width(candidate, size, kind) <= max_w) {
                cur = candidate;
            } else {
                lines.push_back(cur);
                cur.clear();
                if (max_w > 0 && measure_width(word, size, kind) > max_w)
                    push_long_word(word);
                else
                    cur = word;
            }
        }
        i = j;
        if (i < text.size() && text[i] == '\n') {
            lines.push_back(cur);
            cur.clear();
            ++i;
        }
    }
    if (!cur.empty())
        lines.push_back(cur);

    if (wrap_cache_.size() >= kMaxWrapCacheEntries) {
        auto oldest = std::min_element(wrap_cache_.begin(), wrap_cache_.end(),
                                       [](const WrapCacheEntry &a, const WrapCacheEntry &b) {
                                           return a.last_frame < b.last_frame;
                                       });
        *oldest = WrapCacheEntry{text, max_w, es, ek, lines, frame_tick_};
    } else {
        wrap_cache_.push_back(WrapCacheEntry{text, max_w, es, ek, lines, frame_tick_});
    }
    return lines;
}

void ui_fill(SDL_Renderer *r, int x, int y, int w, int h, Rgba c) {
    if (w <= 0 || h <= 0)
        return;
    SDL_Rect rc{x, y, w, h};
    set_col(r, c);
    SDL_RenderFillRect(r, &rc);
}

void ui_fill_circle(SDL_Renderer *r, int cx, int cy, int rad, Rgba c) {
    if (rad <= 0)
        return;
    set_col(r, c);
    for (int dy = -rad; dy <= rad; ++dy) {
        const int dx = static_cast<int>(std::sqrt(static_cast<float>(rad * rad - dy * dy)) + 0.5f);
        SDL_Rect span{cx - dx, cy + dy, dx * 2, 1};
        SDL_RenderFillRect(r, &span);
    }
}

void ui_fill_round_rect(SDL_Renderer *r, int x, int y, int w, int h, int rad, Rgba c) {
    if (w <= 0 || h <= 0)
        return;
    rad = std::max(0, std::min(rad, std::min(w, h) / 2));
    if (rad == 0) {
        ui_fill(r, x, y, w, h, c);
        return;
    }
    set_col(r, c);
    // Middle solid body
    SDL_Rect mid{x, y + rad, w, h - rad * 2};
    SDL_RenderFillRect(r, &mid);
    // Top & bottom rounded horizontal spans
    for (int dy = 0; dy < rad; ++dy) {
        const float fy = static_cast<float>(rad - dy - 0.5f);
        const int inset = rad - static_cast<int>(std::sqrt(static_cast<float>(rad * rad) - fy * fy) + 0.5f);
        SDL_Rect top{x + inset, y + dy, w - inset * 2, 1};
        SDL_Rect bot{x + inset, y + h - 1 - dy, w - inset * 2, 1};
        SDL_RenderFillRect(r, &top);
        SDL_RenderFillRect(r, &bot);
    }
}

void ui_stroke_round_rect(SDL_Renderer *r, int x, int y, int w, int h, int rad, Rgba c) {
    if (w <= 1 || h <= 1)
        return;
    rad = std::max(0, std::min(rad, std::min(w, h) / 2));
    set_col(r, c);
    // Straight edges
    SDL_Rect top{x + rad, y, w - rad * 2, 1};
    SDL_Rect bot{x + rad, y + h - 1, w - rad * 2, 1};
    SDL_Rect left{x, y + rad, 1, h - rad * 2};
    SDL_Rect right{x + w - 1, y + rad, 1, h - rad * 2};
    SDL_RenderFillRect(r, &top);
    SDL_RenderFillRect(r, &bot);
    SDL_RenderFillRect(r, &left);
    SDL_RenderFillRect(r, &right);
    // Corner arcs
    for (int dy = 0; dy < rad; ++dy) {
        const float fy = static_cast<float>(rad - dy - 0.5f);
        const int inset = rad - static_cast<int>(std::sqrt(static_cast<float>(rad * rad) - fy * fy) + 0.5f);
        SDL_RenderDrawPoint(r, x + inset, y + dy);
        SDL_RenderDrawPoint(r, x + w - 1 - inset, y + dy);
        SDL_RenderDrawPoint(r, x + inset, y + h - 1 - dy);
        SDL_RenderDrawPoint(r, x + w - 1 - inset, y + h - 1 - dy);
    }
}

void ui_draw_diamond(SDL_Renderer *r, int cx, int cy, int rad, Rgba c) {
    set_col(r, c);
    for (int dy = -rad; dy <= rad; ++dy) {
        const int half = rad - std::abs(dy);
        SDL_Rect span{cx - half, cy + dy, half * 2 + 1, 1};
        SDL_RenderFillRect(r, &span);
    }
}

void ui_draw_ribbon_bow(SDL_Renderer *r, int cx, int cy, Rgba wing, Rgba center) {
    // Dainty minimal lolita bow: two tiny symmetrical triangles + center jewel + tails
    set_col(r, wing);
    for (int dx = 1; dx <= 6; ++dx) {
        const int h = (dx + 1) / 2;
        SDL_Rect lw{cx - dx - 1, cy - h, 1, h * 2 + 1};
        SDL_Rect rw{cx + dx + 1, cy - h, 1, h * 2 + 1};
        SDL_RenderFillRect(r, &lw);
        SDL_RenderFillRect(r, &rw);
    }
    // Delicate diagonal ribbon tails
    SDL_RenderDrawLine(r, cx - 1, cy + 2, cx - 5, cy + 6);
    SDL_RenderDrawLine(r, cx + 1, cy + 2, cx + 5, cy + 6);
    // Tiny center pearl knot
    ui_draw_diamond(r, cx, cy, 2, center);
}

void ui_draw_lace_divider(SDL_Renderer *r, int x, int y, int w, Rgba line_col, Rgba pearl_col) {
    ui_fill(r, x, y, w, 1, line_col);
    for (int px = x + 4; px < x + w - 4; px += 8) {
        ui_fill(r, px, y - 1, 2, 3, pearl_col);
    }
}

void ui_draw_double_card(SDL_Renderer *r, int x, int y, int w, int h, int rad, Rgba bg, Rgba outer,
                         Rgba inner, Rgba shadow) {
    if (shadow.a > 0)
        ui_fill_round_rect(r, x + 2, y + 3, w, h, rad, shadow);
    ui_fill_round_rect(r, x, y, w, h, rad, bg);
    ui_stroke_round_rect(r, x, y, w, h, rad, outer);
    if (inner.a > 0 && w > 8 && h > 8) {
        ui_stroke_round_rect(r, x + 3, y + 3, w - 6, h - 6, std::max(1, rad - 2), inner);
    }
}

void ui_stroke_circle(SDL_Renderer *r, int cx, int cy, int rad, Rgba c) {
    if (rad <= 0)
        return;
    set_col(r, c);
    // Midpoint circle outline with clean 1px thickness.
    int x = rad, y = 0, err = 1 - rad;
    while (x >= y) {
        SDL_RenderDrawPoint(r, cx + x, cy + y);
        SDL_RenderDrawPoint(r, cx + y, cy + x);
        SDL_RenderDrawPoint(r, cx - y, cy + x);
        SDL_RenderDrawPoint(r, cx - x, cy + y);
        SDL_RenderDrawPoint(r, cx - x, cy - y);
        SDL_RenderDrawPoint(r, cx - y, cy - x);
        SDL_RenderDrawPoint(r, cx + y, cy - x);
        SDL_RenderDrawPoint(r, cx + x, cy - y);
        ++y;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            --x;
            err += 2 * (y - x) + 1;
        }
    }
}

namespace {

int pill_text_width(const char *txt, int min_w) {
    return std::max(min_w, soft_text().measure_width(txt, 8, FontKind::Body) + 10);
}

void draw_filled_chevron_left(SDL_Renderer *r, int tip_x, int cy, int half_h, Rgba col) {
    set_col(r, col);
    for (int i = 0; i <= half_h; ++i) {
        SDL_RenderDrawLine(r, tip_x + i, cy - i, tip_x + i, cy + i);
    }
}

void draw_filled_chevron_right(SDL_Renderer *r, int tip_x, int cy, int half_h, Rgba col) {
    set_col(r, col);
    for (int i = 0; i <= half_h; ++i) {
        SDL_RenderDrawLine(r, tip_x - i, cy - i, tip_x - i, cy + i);
    }
}

} // namespace

int ui_btn_icon_width(ButtonIcon icon) {
    switch (icon) {
    case ButtonIcon::Cross:
    case ButtonIcon::Circle:
    case ButtonIcon::Square:
    case ButtonIcon::Triangle:
    case ButtonIcon::Dpad:
        return 16;
    case ButtonIcon::L:
        return pill_text_width("L", 16);
    case ButtonIcon::R:
        return pill_text_width("R", 16);
    case ButtonIcon::LR:
        return pill_text_width("L/R", 26);
    case ButtonIcon::Arrows:
        return 26;
    case ButtonIcon::Start:
        return pill_text_width("START", 36);
    case ButtonIcon::Select:
        return pill_text_width("SEL", 28);
    default:
        return 16;
    }
}

int ui_draw_btn_icon(SDL_Renderer *r, int x, int cy, ButtonIcon icon) {
    const int w = ui_btn_icon_width(icon);
    const int cx = x + w / 2;
    const Rgba badge_bg{18, 24, 44, 236};
    const Rgba badge_rim{235, 242, 255, 195};
    const Rgba glyph_white{250, 252, 255, 255};

    auto draw_pill = [&](int px, int py, int pw, int ph, const char *txt, Rgba rim) {
        ui_fill_round_rect(r, px, py, pw, ph, 6, badge_bg);
        ui_stroke_round_rect(r, px, py, pw, ph, 6, rim);
        const int tw = soft_text().measure_width(txt, 8, FontKind::Body);
        const int th = 12; // Matches scaled 8pt body line height cleanly across +0..+3
        soft_text().draw(px + (pw - tw) / 2, py + (ph - th) / 2, txt, glyph_white, 8, FontKind::Body);
    };

    switch (icon) {
    case ButtonIcon::Cross: {
        ui_fill_circle(r, cx, cy, 7, badge_bg);
        ui_stroke_circle(r, cx, cy, 7, {126, 184, 255, 225});
        set_col(r, {156, 210, 255, 255});
        SDL_RenderDrawLine(r, cx - 3, cy - 3, cx + 3, cy + 3);
        SDL_RenderDrawLine(r, cx - 2, cy - 3, cx + 3, cy + 2);
        SDL_RenderDrawLine(r, cx - 3, cy - 2, cx + 2, cy + 3);
        SDL_RenderDrawLine(r, cx + 3, cy - 3, cx - 3, cy + 3);
        SDL_RenderDrawLine(r, cx + 2, cy - 3, cx - 3, cy + 2);
        SDL_RenderDrawLine(r, cx + 3, cy - 2, cx - 2, cy + 3);
        break;
    }
    case ButtonIcon::Circle: {
        ui_fill_circle(r, cx, cy, 7, badge_bg);
        ui_stroke_circle(r, cx, cy, 7, {255, 134, 156, 225});
        ui_stroke_circle(r, cx, cy, 3, {255, 168, 186, 255});
        ui_stroke_circle(r, cx, cy, 4, {255, 168, 186, 255});
        break;
    }
    case ButtonIcon::Square: {
        ui_fill_circle(r, cx, cy, 7, badge_bg);
        ui_stroke_circle(r, cx, cy, 7, {236, 154, 218, 225});
        set_col(r, {248, 182, 236, 255});
        SDL_Rect outer{cx - 3, cy - 3, 7, 7};
        SDL_Rect inner{cx - 2, cy - 2, 5, 5};
        SDL_RenderDrawRect(r, &outer);
        SDL_RenderDrawRect(r, &inner);
        break;
    }
    case ButtonIcon::Triangle: {
        ui_fill_circle(r, cx, cy, 7, badge_bg);
        ui_stroke_circle(r, cx, cy, 7, {108, 228, 182, 225});
        set_col(r, {136, 244, 204, 255});
        SDL_RenderDrawLine(r, cx, cy - 4, cx - 4, cy + 3);
        SDL_RenderDrawLine(r, cx, cy - 3, cx - 3, cy + 3);
        SDL_RenderDrawLine(r, cx, cy - 4, cx + 4, cy + 3);
        SDL_RenderDrawLine(r, cx, cy - 3, cx + 3, cy + 3);
        SDL_RenderDrawLine(r, cx - 4, cy + 3, cx + 4, cy + 3);
        SDL_RenderDrawLine(r, cx - 3, cy + 2, cx + 3, cy + 2);
        break;
    }
    case ButtonIcon::L:
        draw_pill(x, cy - 8, w, 16, "L", badge_rim);
        break;
    case ButtonIcon::R:
        draw_pill(x, cy - 8, w, 16, "R", badge_rim);
        break;
    case ButtonIcon::LR:
        draw_pill(x, cy - 8, w, 16, "L/R", badge_rim);
        break;
    case ButtonIcon::Start:
        draw_pill(x, cy - 8, w, 16, "START", {244, 218, 162, 235});
        break;
    case ButtonIcon::Select:
        draw_pill(x, cy - 8, w, 16, "SEL", {196, 210, 248, 235});
        break;
    case ButtonIcon::Arrows: {
        // Pure vector left/right chevrons + divider — crisp at every font scale (+0..+3).
        ui_fill_round_rect(r, x, cy - 8, w, 16, 6, badge_bg);
        ui_stroke_round_rect(r, x, cy - 8, w, 16, 6, badge_rim);
        draw_filled_chevron_left(r, cx - 8, cy, 4, glyph_white);
        ui_fill(r, cx, cy - 4, 1, 9, {235, 242, 255, 130});
        draw_filled_chevron_right(r, cx + 8, cy, 4, glyph_white);
        break;
    }
    case ButtonIcon::Dpad: {
        ui_fill_circle(r, cx, cy, 7, badge_bg);
        ui_stroke_circle(r, cx, cy, 7, badge_rim);
        ui_fill(r, cx - 1, cy - 4, 3, 9, glyph_white);
        ui_fill(r, cx - 4, cy - 1, 9, 3, glyph_white);
        break;
    }
    }
    return w;
}

int ui_measure_prompt_bar(const std::vector<PromptItem> &items, int font_size, int item_gap) {
    SoftText &st = soft_text();
    int total = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0)
            total += item_gap;
        total += ui_btn_icon_width(items[i].icon);
        if (items[i].label != nullptr && items[i].label[0] != '\0') {
            total += 4 + st.measure_width(items[i].label, font_size, FontKind::Body);
        }
    }
    return total;
}

void ui_draw_prompt_bar(SDL_Renderer *r, int x, int cy, const std::vector<PromptItem> &items, Rgba text_col,
                        int font_size, int item_gap) {
    SoftText &st = soft_text();
    int cur_x = x;
    const int ty = cy - (font_size + 4) / 2;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0)
            cur_x += item_gap;
        cur_x += ui_draw_btn_icon(r, cur_x, cy, items[i].icon);
        if (items[i].label != nullptr && items[i].label[0] != '\0') {
            cur_x += 4;
            st.draw(cur_x, ty, items[i].label, text_col, font_size, FontKind::Body);
            cur_x += st.measure_width(items[i].label, font_size, FontKind::Body);
        }
    }
}

void ui_draw_prompt_bar_center(SDL_Renderer *r, int cx, int cy, const std::vector<PromptItem> &items,
                               Rgba text_col, int font_size, int item_gap) {
    const int w = ui_measure_prompt_bar(items, font_size, item_gap);
    ui_draw_prompt_bar(r, cx - w / 2, cy, items, text_col, font_size, item_gap);
}

} // namespace lr
