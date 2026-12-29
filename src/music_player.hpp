#pragma once
// 2000s-inspired serene Japanese summer piano music player UI for Luminous Rabbit (480x272).
// 100% procedural SDL2 art (sky, drifting clouds, green hills, metallic deck, backlit LCD,
// glowing piano keys, and frosted-glass playlist). Contains NO game assets.

#include "museum.hpp"
#include "vn_engine.hpp"

#include <SDL2/SDL.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lr {

constexpr int kSpectrumBands = 16;

// Lock-free real-time PCM spectrum analyzer fed from SDL2_mixer's Mix_SetPostMix callback.
// Zero allocations, zero mutexes, safe on PSP, Linux, and Windows.
void audio_spectrum_feed_pcm(const std::int16_t *samples, int frame_count, int channels, int sample_rate);
void audio_spectrum_read(float out_bars[kSpectrumBands]);
void audio_spectrum_reset();
void audio_spectrum_set_active(bool active);

enum class AudioFilter { All = 0, Bgm = 1, Se = 2 };

struct MusicPlayerState {
    AudioFilter filter{AudioFilter::All};
    int sel{};
    int scroll{};
    std::uint32_t play_start_ms{};
    std::string active_name;
    bool active_is_se{};

    void cycle_filter();
    [[nodiscard]] const char *filter_label() const;
    [[nodiscard]] std::vector<const MuseumEntry *> filtered_items(const Museum &museum) const;
};

// Streams an .ogg track directly to a PSP-XMB-compatible PCM 16-bit .wav file (zero extra deps).
bool export_ogg_to_wav(const std::string &src_ogg, const std::string &dst_wav);

void render_music_player_2000s(SDL_Renderer *r, const Museum &museum, const VnEngine &vn,
                               MusicPlayerState &state, float elapsed, bool sora_sky = false,
                               const std::string &toast_msg = std::string());

void render_music_player_pc(SDL_Renderer *r, const Museum &museum, const VnEngine &vn,
                            MusicPlayerState &state, float elapsed,
                            const std::string &toast_msg = std::string());

} // namespace lr
