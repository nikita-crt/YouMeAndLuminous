#include "music_player.hpp"

#include "soft_ui.hpp"

#include <SDL2/SDL_mixer.h>
#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace lr {
namespace {

constexpr int kScreenW = 480;
constexpr int kScreenH = 272;
constexpr float kPi = 3.14159265358979323846f;

// Log-spaced piano/vocal/string frequencies (E2 .. G8) for balanced 16-band visualization.
constexpr float kBandFreqs[kSpectrumBands] = {
    82.4f,  104.0f, 130.8f, 164.8f,  207.7f,  261.6f,  329.6f,  415.3f,
    523.3f, 659.3f, 830.6f, 1046.5f, 1396.9f, 1975.5f, 2960.0f, 4978.0f,
};

// Gentle presence boost so treble piano notes shine next to warm low chords.
constexpr float kBandGain[kSpectrumBands] = {
    0.85f, 0.90f, 0.95f, 1.00f, 1.05f, 1.10f, 1.18f, 1.28f,
    1.40f, 1.55f, 1.75f, 2.00f, 2.35f, 2.80f, 3.30f, 3.90f,
};

std::atomic<float> g_spectrum_raw[kSpectrumBands]{};
std::atomic<int> g_spectrum_ttl{0};
std::atomic<int> g_spectrum_feed_count{0};
std::atomic<bool> g_spectrum_force_active{false};

// Precomputed Hann window for a 512-sample analysis slice (~11.6 ms @ 44.1 kHz).
constexpr int kSliceLen = 512;
const float *get_hann_window() {
    static float win[kSliceLen];
    static bool init = false;
    if (!init) {
        for (int i = 0; i < kSliceLen; ++i) {
            win[i] =
                0.5f *
                (1.0f - std::cos((2.0f * kPi * static_cast<float>(i)) / static_cast<float>(kSliceLen - 1)));
        }
        init = true;
    }
    return win;
}

using Col = Rgba;

Col lerp_col(Col a, Col b, float t) {
    t = std::max(0.f, std::min(1.f, t));
    return {
        static_cast<std::uint8_t>(a.r + (b.r - a.r) * t),
        static_cast<std::uint8_t>(a.g + (b.g - a.g) * t),
        static_cast<std::uint8_t>(a.b + (b.b - a.b) * t),
        static_cast<std::uint8_t>(a.a + (b.a - a.a) * t),
    };
}

std::string trunc(const std::string &s, std::size_t max_len) {
    if (s.size() <= max_len)
        return s;
    if (max_len <= 2)
        return s.substr(0, max_len);
    return s.substr(0, max_len - 2) + "..";
}

void draw_cloud_soft(SDL_Renderer *r, int cx, int cy, int scale, float alpha_mul, bool sora_sky) {
    const std::uint8_t a_w = static_cast<std::uint8_t>(228 * alpha_mul);
    const std::uint8_t a_s = static_cast<std::uint8_t>(110 * alpha_mul);
    const Col shade = sora_sky ? Col{158, 166, 228, a_s} : Col{182, 214, 240, a_s};
    ui_fill_circle(r, cx - scale, cy + scale / 3, scale * 7 / 10, shade);
    ui_fill_circle(r, cx, cy + scale / 2, scale * 4 / 5, shade);
    ui_fill_circle(r, cx + scale, cy + scale / 3, scale * 2 / 3, shade);
    ui_fill_circle(r, cx - scale, cy, scale * 3 / 4, {248, 252, 255, a_w});
    ui_fill_circle(r, cx - scale / 3, cy - scale / 3, scale, {255, 255, 255, a_w});
    ui_fill_circle(r, cx + scale / 2, cy - scale / 5, scale * 4 / 5, {252, 254, 255, a_w});
    ui_fill_circle(r, cx + scale + scale / 5, cy + scale / 8, scale * 3 / 5, {248, 252, 255, a_w});
}

void draw_landscape(SDL_Renderer *r, float elapsed, bool is_playing, bool sora_sky) {
    (void)sora_sky;
    const Col top = {12, 7, 16, 255};
    const Col mid = {28, 13, 30, 255};
    const Col hor = {48, 22, 46, 255};
    for (int y = 0; y < 180; y += 2) {
        const float t = static_cast<float>(y) / 180.f;
        const Col sky = (t < 0.62f) ? lerp_col(top, mid, t / 0.62f) : lerp_col(mid, hor, (t - 0.62f) / 0.38f);
        ui_fill(r, 0, y, kScreenW, 2, sky);
    }

    // Soft atmospheric moon / beacon glow
    ui_fill_circle(r, 348, 42, 46, {255, 92, 138, 30});
    ui_fill_circle(r, 348, 42, 28, {255, 92, 138, 30});
    ui_fill_circle(r, 348, 42, 13, {210, 234, 255, 76});

    // Distant silhouette ridges
    for (int x = 0; x < kScreenW; x += 2) {
        const float fx = static_cast<float>(x);
        const float h = 32.f + 14.f * std::sin(fx * 0.015f + 0.8f) + 8.f * std::sin(fx * 0.033f + 1.9f);
        const int top_y = 168 - static_cast<int>(h);
        ui_fill(r, x, top_y, 2, kScreenH - top_y, {24, 11, 26, 255});
        ui_fill(r, x, top_y, 2, 2, {235, 98, 146, 155});
    }

    // Foreground horizon
    for (int x = 0; x < kScreenW; x += 2) {
        const float fx = static_cast<float>(x);
        const float h = 22.f + 11.f * std::sin(fx * 0.021f + 2.6f) + 5.f * std::cos(fx * 0.048f);
        const int top_y = 188 - static_cast<int>(h);
        ui_fill(r, x, top_y, 2, kScreenH - top_y, {14, 8, 18, 255});
        ui_fill(r, x, top_y, 2, 2, {92, 188, 244, 155});
    }

    // Lower deck gradient
    for (int y = 188; y < kScreenH; y += 2) {
        const float t = static_cast<float>(y - 188) / static_cast<float>(kScreenH - 188);
        ui_fill(r, 0, y, kScreenW, 2, lerp_col({20, 11, 22, 255}, {8, 5, 10, 255}, t));
    }

    // Subtle atmospheric horizon lines
    for (int i = 0; i < 4; ++i) {
        ui_fill(r, 0, 200 + i * 16, kScreenW, 1, {255, 92, 138, 68});
    }

    // Floating themed motes
    const int mote_count = is_playing ? 22 : 12;
    for (int i = 0; i < mote_count; ++i) {
        const float px = std::fmod(static_cast<float>(i * 73 + 19) + elapsed * (3.6f + (i % 4) * 1.6f),
                                   static_cast<float>(kScreenW));
        const float py =
            46.f + static_cast<float>((i * 41) % 176) + std::sin(elapsed * (1.2f + (i % 3) * 0.4f) + i) * 7.f;
        const float pulse = 0.35f + 0.65f * (0.5f + 0.5f * std::sin(elapsed * 2.4f + i * 1.1f));
        ui_fill_circle(r, static_cast<int>(px), static_cast<int>(py), (i % 4 == 0) ? 2 : 1,
                       {206, 236, 255, static_cast<std::uint8_t>(pulse * (is_playing ? 210.f : 135.f))});
    }
}

void draw_lcd_and_piano(SDL_Renderer *r, int dx, int dy, int dw, const std::string &title, bool is_playing,
                        bool is_se, std::uint32_t elapsed_sec, const float bars[kSpectrumBands]) {
    SoftText &st = soft_text();
    const int lx = dx + 11;
    const int ly = dy + 24;
    const int lw = dw - 22;
    const int lh = 76;

    // Soft recessed bezel + deep teal 2000s backlit LCD
    ui_fill_round_rect(r, lx - 2, ly - 2, lw + 4, lh + 4, 9, {158, 178, 192, 230});
    ui_fill_round_rect(r, lx, ly, lw, lh, 7, {20, 48, 52, 248});
    // Delicate glass sheen across upper half
    ui_fill_round_rect(r, lx + 2, ly + 2, lw - 4, 18, 6, {255, 255, 255, 22});
    ui_stroke_round_rect(r, lx, ly, lw, lh, 7, {72, 130, 128, 210});

    // Status pill & MM:SS timer
    const char *st_lbl = is_playing ? (is_se ? "SFX" : "PLAY") : "STOP";
    const Col st_col =
        is_playing ? (is_se ? Col{252, 224, 146, 255} : Col{142, 248, 198, 255}) : Col{182, 208, 212, 255};
    ui_fill_round_rect(r, lx + 8, ly + 7, 42, 14, 6,
                       is_playing ? Col{40, 104, 82, 238} : Col{36, 62, 66, 235});
    ui_stroke_round_rect(r, lx + 8, ly + 7, 42, 14, 6, st_col);
    st.draw_center(lx + 29, ly + 7, st_lbl, st_col, 9, FontKind::Body);

    if (is_playing) {
        char timer[16];
        std::snprintf(timer, sizeof timer, "%02u:%02u", static_cast<unsigned>(elapsed_sec / 60u),
                      static_cast<unsigned>(elapsed_sec % 60u));
        st.draw(lx + lw - 40, ly + 7, timer, {178, 252, 214, 255}, 10, FontKind::Body);
    } else {
        st.draw(lx + lw - 34, ly + 7, "--:--", {128, 162, 166, 255}, 10, FontKind::Body);
    }

    // Smooth track title inside LCD
    const std::string show_title = title.empty() ? "Select a track" : trunc(title, 26);
    st.draw(lx + 10, ly + 23, show_title, {240, 255, 248, 255}, 12, FontKind::Title);

    // 16-band real-time audio spectrum analyzer (driven by live SDL2_mixer PCM)
    const int bar_count = kSpectrumBands;
    const int bar_step = 12;
    const int eq_start_x = lx + (lw - bar_count * bar_step) / 2 + 1;
    const int base_y = ly + lh - 7;
    const int max_h = 26;
    for (int i = 0; i < bar_count; ++i) {
        const float lvl = std::max(0.0f, std::min(1.0f, bars[i]));
        const int h = (lvl > 0.02f) ? (2 + static_cast<int>(lvl * static_cast<float>(max_h))) : 2;
        const int bx = eq_start_x + i * bar_step;
        for (int seg = 0; seg < h; seg += 3) {
            const float ratio = static_cast<float>(seg) / static_cast<float>(max_h);
            const Col seg_c = (lvl > 0.02f) ? lerp_col({88, 224, 174, 232}, {214, 255, 210, 250}, ratio)
                                            : Col{52, 92, 94, 175};
            ui_fill(r, bx, base_y - seg - 2, bar_step - 3, 2, seg_c);
        }
    }

    // Soft mini piano keyboard strip (14 ivory keys + rounded ebony keys)
    const int kx = dx + 11;
    const int ky = ly + lh + 9;
    const int kw = dw - 22;
    const int kh = 28;
    constexpr int kWhite = 14;
    const int key_w = kw / kWhite;
    const int start_x = kx + (kw - key_w * kWhite) / 2;

    ui_fill_round_rect(r, start_x - 3, ky - 2, key_w * kWhite + 6, kh + 4, 4, {104, 130, 140, 210});

    // Map the 16 live frequency bands directly onto the 14 piano keys.
    for (int k = 0; k < kWhite; ++k) {
        const int b0 = (k * kSpectrumBands) / kWhite;
        const int b1 = std::min(kSpectrumBands - 1, b0 + 1);
        const float energy = std::max(bars[b0], bars[b1]);
        const bool lit = is_playing && (energy > 0.38f);
        const Col wc = lit ? lerp_col({218, 252, 236, 255}, {148, 236, 204, 255},
                                      std::min(1.0f, (energy - 0.38f) * 1.8f))
                           : Col{252, 254, 252, 255};
        ui_fill_round_rect(r, start_x + k * key_w, ky, key_w - 1, kh, 2, wc);
        if (lit)
            ui_fill(r, start_x + k * key_w, ky + kh - 3, key_w - 1, 2, {74, 198, 152, 255});
    }
    static const bool kHasBlack[7] = {true, true, false, true, true, true, false};
    for (int k = 0; k < kWhite - 1; ++k) {
        if (!kHasBlack[k % 7])
            continue;
        const int bx = start_x + (k + 1) * key_w - key_w / 3;
        const int bw = std::max(4, key_w * 2 / 3 - 1);
        ui_fill_round_rect(r, bx, ky, bw, kh * 3 / 5, 2, {38, 52, 62, 255});
        ui_fill(r, bx + 1, ky + 1, std::max(2, bw - 2), 2, {86, 114, 126, 180});
    }
}

void draw_transport_bar(SDL_Renderer *r, int dx, int dy, int dw, bool is_playing, float progress,
                        const char *filter_label) {
    SoftText &st = soft_text();
    const int py = dy + 144;
    const int bar_x = dx + 13;
    const int bar_w = dw - 26;

    // Soft rounded aqua progress groove (synced to real track position when available)
    ui_fill_round_rect(r, bar_x, py, bar_w, 5, 2, {164, 190, 200, 225});
    if (is_playing) {
        const float p = std::max(0.0f, std::min(1.0f, progress));
        const int fill_w = std::max(8, static_cast<int>(p * (bar_w - 2)));
        ui_fill_round_rect(r, bar_x + 1, py + 1, fill_w, 3, 1, {86, 178, 244, 255});
        ui_fill_circle(r, bar_x + fill_w, py + 2, 4, {255, 255, 255, 250});
        ui_fill_circle(r, bar_x + fill_w, py + 2, 2, {62, 178, 138, 255});
    }

    const int by = py + 11;
    auto btn = [&](int x, int w, const char *lbl, bool accent_on) {
        const Col bg = accent_on ? Col{86, 178, 244, 255} : Col{18, 28, 44, 242};
        const Col out = accent_on ? Col{255, 92, 138, 218} : Col{92, 200, 255, 215};
        ui_fill_round_rect(r, x, by, w, 20, 9, bg);
        ui_stroke_round_rect(r, x, by, w, 20, 9, out);
        st.draw_center(x + w / 2, by + 3, lbl, accent_on ? Col{255, 255, 255, 255} : Col{232, 244, 255, 255},
                       10, FontKind::Body);
    };

    btn(dx + 12, 34, "Prev", false);
    btn(dx + 52, 66, is_playing ? "Stop" : "Play", is_playing);
    btn(dx + 124, 34, "Next", false);
    btn(dx + dw - 64, 52, filter_label, false);
}

void draw_playlist(SDL_Renderer *r, int px, int py, int pw, int ph,
                   const std::vector<const MuseumEntry *> &items, MusicPlayerState &state,
                   const std::string &playing_name, const Museum &museum, float anim_t) {
    SoftText &st = soft_text();
    ui_draw_double_card(r, px, py, pw, ph, 12, {20, 11, 22, 240}, {255, 92, 138, 218}, {132, 54, 92, 118},
                        {4, 4, 8, 130});

    char hdr[48];
    if (items.empty())
        std::snprintf(hdr, sizeof hdr, "%s (0)", state.filter_label());
    else
        std::snprintf(hdr, sizeof hdr, "%s  %d / %zu", state.filter_label(), state.sel + 1, items.size());
    st.draw(px + 12, py + 7, hdr, {204, 234, 255, 255}, 10, FontKind::Body);

    char counts[32];
    std::snprintf(counts, sizeof counts, "%zuB · %zuS", museum.bgm_count(), museum.se_count());
    const int cw = st.measure_width(counts, 10, FontKind::Body);
    st.draw(px + pw - cw - 12, py + 7, counts, {152, 192, 228, 255}, 10, FontKind::Body);
    ui_draw_lace_divider(r, px + 10, py + 24, pw - 20, {132, 54, 92, 185}, {255, 92, 138, 205});

    if (items.empty()) {
        st.draw_center(px + pw / 2, py + 72, "No .ogg tracks found", {72, 108, 104, 255}, 11, FontKind::Body);
        st.draw_center(px + pw / 2, py + 90, "in data/bgm/ or data/se/", {98, 130, 126, 255}, 10,
                       FontKind::Body);
        return;
    }

    constexpr int kRows = 7;
    clamp_scroll(state.sel, state.scroll, static_cast<int>(items.size()), kRows);

    for (int row = 0; row < kRows; ++row) {
        const int idx = state.scroll + row;
        if (idx >= static_cast<int>(items.size()))
            break;
        const MuseumEntry &item = *items[static_cast<std::size_t>(idx)];
        const bool is_sel = (idx == state.sel);
        const bool is_now = (!playing_name.empty() && playing_name == item.name);
        const int ry = py + 30 + row * 21;

        if (is_sel) {
            ui_fill_round_rect(r, px + 8, ry - 1, pw - 22, 19, 8, {36, 86, 136, 235});
        } else if (is_now) {
            ui_fill_round_rect(r, px + 8, ry - 1, pw - 22, 19, 8, {20, 44, 72, 215});
        }

        const char *tag = item.is_se ? "SE" : "BGM";
        const Col tag_col = is_sel ? Col{255, 255, 255, 255}
                                   : (item.is_se ? Col{172, 232, 206, 255} : Col{128, 206, 255, 255});
        const Col name_col = is_sel ? Col{255, 255, 255, 255} : Col{238, 246, 255, 255};
        st.draw(px + 15, ry + 1, tag, tag_col, 9, FontKind::Body);
        st.draw(px + 42, ry + 1, trunc(item.name, 16), name_col, 11, FontKind::Body);

        if (is_now) {
            const float p = 0.55f + 0.45f * std::sin(anim_t * 4.0f);
            ui_draw_diamond(r, px + pw - 22, ry + 8, 3,
                            is_sel ? Col{255, 255, 255, static_cast<std::uint8_t>(p * 255.f)}
                                   : Col{36, 148, 106, static_cast<std::uint8_t>(p * 255.f)});
        }
    }

    const int count = static_cast<int>(items.size());
    if (count > kRows) {
        const int sx = px + pw - 9;
        const int sy = py + 30;
        const int sh = kRows * 21 - 4;
        ui_fill_round_rect(r, sx, sy, 4, sh, 2, {196, 220, 216, 190});
        const int thumb_h = std::max(14, sh * kRows / count);
        const int thumb_y = sy + (sh - thumb_h) * state.scroll / (count - kRows);
        ui_fill_round_rect(r, sx, thumb_y, 4, thumb_h, 2, {66, 168, 132, 240});
    }
}

} // namespace

void MusicPlayerState::cycle_filter() {
    if (filter == AudioFilter::All)
        filter = AudioFilter::Bgm;
    else if (filter == AudioFilter::Bgm)
        filter = AudioFilter::Se;
    else
        filter = AudioFilter::All;
    sel = 0;
    scroll = 0;
}

const char *MusicPlayerState::filter_label() const {
    if (filter == AudioFilter::Bgm)
        return "BGM";
    if (filter == AudioFilter::Se)
        return "SE";
    return "All";
}

std::vector<const MuseumEntry *> MusicPlayerState::filtered_items(const Museum &museum) const {
    std::vector<const MuseumEntry *> out;
    const auto &all = museum.audio();
    out.reserve(all.size());
    for (const MuseumEntry &e : all) {
        if (filter == AudioFilter::Bgm && e.is_se)
            continue;
        if (filter == AudioFilter::Se && !e.is_se)
            continue;
        out.push_back(&e);
    }
    return out;
}

void audio_spectrum_set_active(bool active) {
    g_spectrum_force_active.store(active, std::memory_order_relaxed);
    if (active)
        g_spectrum_ttl.store(30, std::memory_order_relaxed);
}

void audio_spectrum_reset() {
    for (int i = 0; i < kSpectrumBands; ++i) {
        g_spectrum_raw[i].store(0.0f, std::memory_order_relaxed);
    }
}

void audio_spectrum_read(float out_bars[kSpectrumBands]) {
    g_spectrum_ttl.store(30, std::memory_order_relaxed);
    for (int i = 0; i < kSpectrumBands; ++i) {
        out_bars[i] = g_spectrum_raw[i].load(std::memory_order_relaxed);
    }
}

void audio_spectrum_feed_pcm(const std::int16_t *samples, int frame_count, int channels, int sample_rate) {
    if (samples == nullptr || frame_count <= 0 || channels <= 0 || sample_rate <= 0)
        return;

    if (!g_spectrum_force_active.load(std::memory_order_relaxed)) {
        const int ttl = g_spectrum_ttl.load(std::memory_order_relaxed);
        if (ttl <= 0)
            return;
        g_spectrum_ttl.store(ttl - 1, std::memory_order_relaxed);
    }

    // Recompute Goertzel coefficients only if sample rate ever changes.
    static int cached_sr = 0;
    static float coeff[kSpectrumBands]{};
    if (cached_sr != sample_rate) {
        for (int b = 0; b < kSpectrumBands; ++b) {
            const float omega = (2.0f * kPi * kBandFreqs[b]) / static_cast<float>(sample_rate);
            coeff[b] = 2.0f * std::cos(omega);
        }
        cached_sr = sample_rate;
    }

    const int slice_n = std::min(frame_count, kSliceLen);
    if (slice_n < 32)
        return;
    const float *win = get_hann_window();
    const bool full_win = (slice_n == kSliceLen);

    // Inspect up to 2 slices per callback so short piano transients inside a 2048-frame buffer aren't missed.
    const int num_slices = (frame_count >= kSliceLen * 2) ? 2 : 1;
    float band_peak[kSpectrumBands]{};

    for (int s = 0; s < num_slices; ++s) {
        const int offset = (num_slices == 2 && s == 1) ? (frame_count - slice_n) : 0;
        float mono[kSliceLen];
        float rms_acc = 0.0f;
        for (int i = 0; i < slice_n; ++i) {
            const std::int16_t *fp = samples + (offset + i) * channels;
            float m = static_cast<float>(fp[0]);
            if (channels >= 2)
                m = 0.5f * (m + static_cast<float>(fp[1]));
            m *= (1.0f / 32768.0f);
            rms_acc += m * m;
            const float w = full_win ? win[i]
                                     : 0.5f * (1.0f - std::cos((2.0f * kPi * static_cast<float>(i)) /
                                                               static_cast<float>(slice_n - 1)));
            mono[i] = m * w;
        }
        if (rms_acc < 1e-7f)
            continue;

        const float norm = 2.0f / static_cast<float>(slice_n);
        for (int b = 0; b < kSpectrumBands; ++b) {
            const float c = coeff[b];
            float q0 = 0.0f;
            float q1 = 0.0f;
            float q2 = 0.0f;
            for (int i = 0; i < slice_n; ++i) {
                q0 = c * q1 - q2 + mono[i];
                q2 = q1;
                q1 = q0;
            }
            const float pwr = std::max(0.0f, q1 * q1 + q2 * q2 - c * q1 * q2);
            const float mag = std::sqrt(pwr) * norm * kBandGain[b];
            if (mag > band_peak[b])
                band_peak[b] = mag;
        }
    }

    for (int b = 0; b < kSpectrumBands; ++b) {
        const float mag = band_peak[b];
        float lvl = 0.0f;
        if (mag > 1e-5f) {
            // Musical dB curve: quiet piano decay (~-46 dB) to bright chords (~-4 dB).
            const float db = 20.0f * std::log10(mag + 1e-6f);
            lvl = std::max(0.0f, std::min(1.0f, (db + 48.0f) / 44.0f));
        }
        g_spectrum_raw[b].store(lvl, std::memory_order_relaxed);
    }
    g_spectrum_feed_count.fetch_add(1, std::memory_order_relaxed);
}

static void write_u16_le(std::uint8_t *p, std::uint16_t v) {
    p[0] = static_cast<std::uint8_t>(v & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
}

static void write_u32_le(std::uint8_t *p, std::uint32_t v) {
    p[0] = static_cast<std::uint8_t>(v & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

bool export_ogg_to_wav(const std::string &src_ogg, const std::string &dst_wav) {
    OggVorbis_File vf{};
    if (ov_fopen(src_ogg.c_str(), &vf) != 0)
        return false;
    vorbis_info *vi = ov_info(&vf, -1);
    if (vi == nullptr || vi->rate <= 0 || vi->channels <= 0) {
        ov_clear(&vf);
        return false;
    }
    const std::uint16_t channels = static_cast<std::uint16_t>(std::min(2, vi->channels));
    const std::uint32_t sample_rate = static_cast<std::uint32_t>(vi->rate);
    const std::uint16_t bits = 16;
    const std::uint16_t block_align = static_cast<std::uint16_t>(channels * (bits / 8));
    const std::uint32_t byte_rate = sample_rate * block_align;

    std::FILE *out = std::fopen(dst_wav.c_str(), "wb");
    if (out == nullptr) {
        ov_clear(&vf);
        return false;
    }

    // Reserve 44-byte RIFF/WAVE header (filled with exact byte counts at EOF).
    std::uint8_t hdr[44]{};
    std::fwrite(hdr, 1, sizeof hdr, out);

    char buf[8192];
    int section = 0;
    std::uint64_t data_bytes = 0;
    bool write_ok = true;
    while (write_ok) {
        const long got = ov_read(&vf, buf, static_cast<int>(sizeof buf), 0, 2, 1, &section);
        if (got == 0)
            break;
        if (got < 0)
            continue; // skip recoverable stream hole
        if (std::fwrite(buf, 1, static_cast<std::size_t>(got), out) != static_cast<std::size_t>(got)) {
            write_ok = false;
            break;
        }
        data_bytes += static_cast<std::uint64_t>(got);
    }
    ov_clear(&vf);

    if (!write_ok || data_bytes == 0 || data_bytes > 0xFFFFFF00ull) {
        std::fclose(out);
        std::remove(dst_wav.c_str());
        return false;
    }

    const std::uint32_t dsize = static_cast<std::uint32_t>(data_bytes);
    std::memcpy(hdr + 0, "RIFF", 4);
    write_u32_le(hdr + 4, 36u + dsize);
    std::memcpy(hdr + 8, "WAVEfmt ", 8);
    write_u32_le(hdr + 16, 16u);
    write_u16_le(hdr + 20, 1u); // Linear PCM
    write_u16_le(hdr + 22, channels);
    write_u32_le(hdr + 24, sample_rate);
    write_u32_le(hdr + 28, byte_rate);
    write_u16_le(hdr + 32, block_align);
    write_u16_le(hdr + 34, bits);
    std::memcpy(hdr + 36, "data", 4);
    write_u32_le(hdr + 40, dsize);

    std::fseek(out, 0, SEEK_SET);
    std::fwrite(hdr, 1, sizeof hdr, out);
    std::fclose(out);
    return true;
}

static std::string track_display_name(const std::string &raw) {
    // Verified mapping from sys_extra_media.nut (ttbXX / bgmXX -> official OST title).
    static const struct {
        const char *id;
        const char *title;
    } kTotonoTitles[] = {
        {"ttb27", "Liebestraume No. 3"},
        {"ttb17", "Reality/Fiction"},
        {"ttb01", "Save/Load"},
        {"ttb04", "Blissfully Ordinary"},
        {"ttb03", "Every Boy Has His Dream"},
        {"ttb05", "Walking Home At Sunset"},
        {"ttb06", "Hesitation"},
        {"ttb12", "Hopes and Fears"},
        {"ttb07", "No Proof; And So I Pray"},
        {"ttb10", "With You"},
        {"ttb09", "FRIENDS!"},
        {"ttb16", "YOU and ME"},
        {"ttb25", "Send/Receive"},
        {"ttb18", "Concealed, Muffled"},
        {"ttb19", "Why?"},
        {"ttb24", "Dying to Go Back"},
        {"ttb02", "Always and Forever"},
        {"ttb15", "Fleeting/Forever"},
        {"ttb23", "DaNGeR"},
        {"ttb11", "Anytime, Anywhere"},
        {"ttb21", "Mundanely Mundane"},
        {"ttb22", "Where Are We?"},
        {"ttb13", "Dying to Tell You"},
        {"ttb14", "Impulse/Impulse"},
        {"ttb26", "YOU and HER"},
        {"ttb08", "Heart"},
        {"bgm27", "Liebestraume No. 3"},
        {"bgm17", "Reality/Fiction"},
        {"bgm01", "Save/Load"},
        {"bgm26", "YOU and HER"},
        {"tts_ed1", "Ending I"},
        {"tts_ed1_inst", "Ending I (Inst.)"},
        {"tts_ed2", "Ending II"},
        {"tts_ed2_inst", "Ending II (Inst.)"},
    };
    for (const auto &it : kTotonoTitles) {
        if (raw == it.id)
            return it.title;
    }
    return raw;
}

void render_music_player_2000s(SDL_Renderer *r, const Museum &museum, const VnEngine &vn,
                               MusicPlayerState &state, float elapsed, bool sora_sky,
                               const std::string &toast_msg) {
    SoftText &st = soft_text();
    const bool is_playing = vn.is_audio_playing();
    const std::string playing_name = is_playing ? vn.playing_label() : std::string();
    std::uint32_t elapsed_sec = 0;
    if (is_playing && state.play_start_ms > 0) {
        elapsed_sec = (SDL_GetTicks() - state.play_start_ms) / 1000u;
    }

    // Smooth live spectrum bars: instant attack on new notes, gentle decay on silence/release.
    static float s_smooth[kSpectrumBands]{};
    static float s_last_elapsed = -1.0f;
    float dt = (s_last_elapsed >= 0.0f) ? (elapsed - s_last_elapsed) : 0.016f;
    s_last_elapsed = elapsed;
    dt = std::max(0.001f, std::min(0.1f, dt));

    float live[kSpectrumBands]{};
    if (is_playing) {
        audio_spectrum_read(live);
    } else {
        audio_spectrum_read(live); // keeps TTL primed cleanly while clearing decay
        std::memset(live, 0, sizeof live);
    }
    const float decay = std::exp(-dt * 9.5f);
    const float attack = 1.0f - std::exp(-dt * 32.0f);
    for (int i = 0; i < kSpectrumBands; ++i) {
        const float target = live[i];
        if (target >= s_smooth[i]) {
            s_smooth[i] += (target - s_smooth[i]) * attack;
        } else {
            s_smooth[i] = target + (s_smooth[i] - target) * decay;
            if (s_smooth[i] < 0.01f)
                s_smooth[i] = 0.0f;
        }
    }

    // Compute real transport progress when SDL2_mixer exposes duration/position (2.6+).
    float progress = 0.0f;
    if (is_playing) {
#if defined(SDL_MIXER_VERSION_ATLEAST) && SDL_MIXER_VERSION_ATLEAST(2, 6, 0)
        if (!state.active_is_se && Mix_PlayingMusic() != 0) {
            const double dur = Mix_MusicDuration(nullptr);
            const double pos = Mix_GetMusicPosition(nullptr);
            if (dur > 0.1 && pos >= 0.0) {
                progress = static_cast<float>(std::fmod(pos, dur) / dur);
            } else {
                progress = std::fmod(static_cast<float>(elapsed_sec) / 120.0f, 1.0f);
            }
        } else {
            progress = std::fmod(static_cast<float>(SDL_GetTicks() - state.play_start_ms) / 3000.0f, 1.0f);
        }
#else
        progress = std::fmod(static_cast<float>(elapsed_sec) / 120.0f, 1.0f);
#endif
    }

    draw_landscape(r, elapsed, is_playing, sora_sky);

    // Header
    st.draw_shadow(20, 8, "Music & SFX", {255, 244, 240, 255}, {38, 19, 32, 200}, 19, FontKind::Title);
    st.draw_shadow(22, 31, "Totono Soundtrack Player", {255, 224, 236, 255}, {44, 14, 30, 175}, 11,
                   FontKind::Body);

    // Soft top-right rounded status pill
    const char *badge_lbl = is_playing ? "Now Playing" : "Rose Deck";
    ui_fill_round_rect(r, 344, 15, 118, 20, 10, {20, 11, 22, 232});
    ui_stroke_round_rect(r, 344, 15, 118, 20, 10, {255, 92, 138, 220});
    ui_draw_diamond(r, 356, 25, 3, is_playing ? Col{255, 136, 174, 255} : Col{92, 200, 255, 220});
    st.draw(364, 18, badge_lbl, is_playing ? Col{255, 238, 236, 255} : Col{92, 200, 255, 255}, 10,
            FontKind::Body);

    // Left: Themed Audio Player deck
    constexpr int dx = 18, dy = 52, dw = 242, dh = 188;
    ui_draw_double_card(r, dx, dy, dw, dh, 12, {20, 11, 22, 242}, {255, 92, 138, 220}, {132, 54, 92, 128},
                        {4, 4, 8, 140});
    st.draw(dx + 12, dy + 8, "Luminous Sound", {255, 136, 174, 255}, 10, FontKind::Title);
    st.draw(dx + dw - 34, dy + 9, "OGG", {92, 200, 255, 255}, 9, FontKind::Body);

    const auto items = state.filtered_items(museum);
    if (!items.empty()) {
        state.sel = std::max(0, std::min(state.sel, static_cast<int>(items.size()) - 1));
    } else {
        state.sel = 0;
    }

    const std::string lcd_raw =
        !playing_name.empty() ? playing_name
                              : (!items.empty() ? items[static_cast<std::size_t>(state.sel)]->name : "");
    const std::string lcd_title = track_display_name(lcd_raw);
    draw_lcd_and_piano(r, dx, dy, dw, lcd_title, is_playing, state.active_is_se, elapsed_sec, s_smooth);
    draw_transport_bar(r, dx, dy, dw, is_playing, progress, state.filter_label());

    // Right: Frosted ivory-glass Playlist
    draw_playlist(r, 270, 52, 192, 188, items, state, playing_name, museum, elapsed);

    if (!toast_msg.empty()) {
        const int tw = std::max(132, st.measure_width(toast_msg, 10, FontKind::Body) + 24);
        ui_fill_round_rect(r, (kScreenW - tw) / 2, 14, tw, 22, 11, {34, 138, 98, 240});
        ui_stroke_round_rect(r, (kScreenW - tw) / 2, 14, tw, 22, 11, {198, 252, 228, 225});
        st.draw_center(kScreenW / 2, 18, toast_msg, {255, 255, 255, 255}, 10, FontKind::Body);
    }

    // Bottom themed footer bar
    ui_fill(r, 0, kScreenH - 22, kScreenW, 22, {8, 12, 20, 238});
    ui_fill(r, 0, kScreenH - 22, kScreenW, 1, {255, 92, 138, 185});
    ui_draw_prompt_bar_center(r, kScreenW / 2, kScreenH - 11,
                              {
                                  {ButtonIcon::Cross, "Play"},
                                  {ButtonIcon::Square, "Stop"},
                                  {ButtonIcon::Triangle, "Filter"},
                                  {ButtonIcon::Start, "Save WAV"},
                                  {ButtonIcon::LR, "Room"},
                                  {ButtonIcon::Circle, "Back"},
                              },
                              {234, 246, 255, 255}, 9, 8);
}

static void draw_filled_tri(SDL_Renderer *r, int x0, int y0, int x1, int y1, int x2, int y2, Col c) {
    // Simple scanline fill for small minimalist transport/speaker icons (zero extra SDL deps).
    const int min_y = std::min(y0, std::min(y1, y2));
    const int max_y = std::max(y0, std::max(y1, y2));
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
    for (int y = min_y; y <= max_y; ++y) {
        int xs[3], n = 0;
        auto edge = [&](int ax, int ay, int bx, int by) {
            if ((ay <= y && by > y) || (by <= y && ay > y)) {
                xs[n++] = ax + (y - ay) * (bx - ax) / (by - ay);
            }
        };
        edge(x0, y0, x1, y1);
        edge(x1, y1, x2, y2);
        edge(x2, y2, x0, y0);
        if (n >= 2) {
            if (xs[0] > xs[1])
                std::swap(xs[0], xs[1]);
            SDL_RenderDrawLine(r, xs[0], y, xs[1], y);
        }
    }
}

void render_music_player_pc(SDL_Renderer *r, const Museum &museum, const VnEngine &vn,
                            MusicPlayerState &state, float elapsed, const std::string &toast_msg) {
    (void)elapsed;
    SoftText &st = soft_text();
    const auto items = state.filtered_items(museum);
    const int n = static_cast<int>(items.size());
    if (n > 0)
        state.sel = std::max(0, std::min(n - 1, state.sel));

    const bool playing = vn.is_audio_playing();
    const std::string playing_name = playing ? vn.playing_label() : std::string();

    // Minimalist Steam/PC Remaster light canvas
    ui_fill(r, 0, 0, kScreenW, kScreenH, {245, 245, 245, 255});

    // Top tab bar (white header + active charcoal "Music" tab + small notch triangle)
    ui_fill(r, 0, 0, kScreenW, 24, {255, 255, 255, 255});
    ui_fill(r, 0, 24, kScreenW, 1, {218, 218, 218, 255});
    ui_fill(r, 34, 0, 1, 24, {226, 226, 226, 255});
    st.draw_center(17, 6, "<", {96, 96, 96, 255}, 12, FontKind::Title);

    st.draw_center(104, 6, "CG", {90, 90, 90, 255}, 10, FontKind::Title);
    const int tab_x = 176, tab_w = 128;
    ui_fill(r, tab_x, 0, tab_w, 24, {52, 52, 52, 255});
    st.draw_center(tab_x + tab_w / 2, 6, "Music", {255, 255, 255, 255}, 10, FontKind::Title);
    draw_filled_tri(r, kScreenW / 2 - 5, 24, kScreenW / 2 + 5, 24, kScreenW / 2, 29, {52, 52, 52, 255});

    // Filter badge on far right
    st.draw_center(430, 7, state.filter_label(), {120, 120, 120, 255}, 8, FontKind::Body);

    // Centered minimalist transport icons (|<<  || / >  >>|)
    const int cy = 44;
    const Col icon_c{56, 56, 56, 255};
    // Prev
    ui_fill(r, 206, cy - 6, 2, 12, icon_c);
    draw_filled_tri(r, 214, cy - 6, 214, cy + 6, 208, cy, icon_c);
    draw_filled_tri(r, 220, cy - 6, 220, cy + 6, 214, cy, icon_c);
    // Play / Pause
    if (playing) {
        ui_fill(r, 234, cy - 7, 4, 14, icon_c);
        ui_fill(r, 242, cy - 7, 4, 14, icon_c);
    } else {
        draw_filled_tri(r, 235, cy - 7, 235, cy + 7, 247, cy, icon_c);
    }
    // Next
    draw_filled_tri(r, 260, cy - 6, 260, cy + 6, 266, cy, icon_c);
    draw_filled_tri(r, 266, cy - 6, 266, cy + 6, 272, cy, icon_c);
    ui_fill(r, 272, cy - 6, 2, 12, icon_c);

    // 3-column numbered tracklist (11 rows x 3 cols = 33 per page)
    constexpr int kRowsPerCol = 11;
    constexpr int kCols = 3;
    constexpr int kPageSize = kRowsPerCol * kCols;
    const int page = (n > 0) ? (state.sel / kPageSize) : 0;
    const int page_start = page * kPageSize;
    const int col_w = 150;
    const int start_x = 16;
    const int start_y = 64;
    const int row_h = 16;

    if (n == 0) {
        st.draw_center(kScreenW / 2, 136, "No audio tracks found.", {120, 120, 120, 255}, 10, FontKind::Body);
    } else {
        for (int i = 0; i < kPageSize && (page_start + i) < n; ++i) {
            const int idx = page_start + i;
            const int col = i / kRowsPerCol;
            const int row = i % kRowsPerCol;
            const int x = start_x + col * col_w;
            const int y = start_y + row * row_h;
            const MuseumEntry &e = *items[static_cast<std::size_t>(idx)];
            const bool is_sel = (idx == state.sel);
            const bool is_act = (playing && e.name == playing_name);

            if (is_act) {
                // Small speaker icon in place of track number
                ui_fill(r, x + 2, y + 5, 3, 5, {82, 82, 82, 255});
                draw_filled_tri(r, x + 5, y + 5, x + 9, y + 2, x + 9, y + 13, {82, 82, 82, 255});
            } else {
                char num[12];
                std::snprintf(num, sizeof num, "%d", idx + 1);
                st.draw_center(x + 8, y + 2, num, {154, 154, 154, 255}, 8, FontKind::Body);
            }

            std::string label = track_display_name(e.name);
            if (label.size() > 19u)
                label = label.substr(0, 18u) + "..";

            if (is_sel || is_act) {
                const Col pill_bg = is_act ? Col{98, 98, 98, 255} : Col{124, 124, 124, 255};
                ui_fill_round_rect(r, x + 19, y, 122, 15, 7, pill_bg);
                st.draw(x + 26, y + 2, label, {255, 255, 255, 255}, 8, FontKind::Title);
            } else {
                st.draw(x + 26, y + 2, label, {44, 44, 44, 255}, 8, FontKind::Title);
            }
        }
    }

    if (!toast_msg.empty()) {
        const int tw = std::max(120, st.measure_width(toast_msg, 9, FontKind::Body) + 22);
        ui_fill_round_rect(r, (kScreenW - tw) / 2, 28, tw, 18, 9, {52, 52, 52, 238});
        st.draw_center(kScreenW / 2, 31, toast_msg, {255, 255, 255, 255}, 9, FontKind::Body);
    }

    // Minimalist bottom hint bar
    ui_fill(r, 0, kScreenH - 18, kScreenW, 18, {236, 236, 236, 255});
    ui_fill(r, 0, kScreenH - 18, kScreenW, 1, {214, 214, 214, 255});
    ui_draw_prompt_bar_center(r, kScreenW / 2, kScreenH - 9,
                              {
                                  {ButtonIcon::Cross, "Play"},
                                  {ButtonIcon::Square, "Stop"},
                                  {ButtonIcon::Triangle, "Filter"},
                                  {ButtonIcon::Start, "WAV"},
                                  {ButtonIcon::LR, "Room"},
                                  {ButtonIcon::Circle, "Back"},
                              },
                              {78, 78, 78, 255}, 8, 8);
}

} // namespace lr
