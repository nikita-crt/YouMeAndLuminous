#include "vn_audio_internal.hpp"
#include "vn_engine.hpp"

#include "music_player.hpp"

#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <vector>

namespace lr {
namespace {

constexpr int kChSfx = 0;
constexpr int kChVoice = 1;
constexpr int kChEnvSe = 2;

std::string lower_str(std::string s) {
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

int scale_vol(int master, int chan) {
    const int pct = std::max(0, std::min(100, (master * chan) / 100));
    return pct * MIX_MAX_VOLUME / 100;
}

int g_mix_freq = 44100;
std::uint16_t g_mix_fmt = AUDIO_S16SYS;
int g_mix_channels = 2;
std::atomic<int> g_voice_vol_q15{32768};

struct MemOggSource {
    std::vector<std::uint8_t> data;
    std::size_t pos{};
};

std::size_t mem_ogg_read(void *ptr, std::size_t size, std::size_t nmemb, void *datasource) {
    auto *src = static_cast<MemOggSource *>(datasource);
    if (src == nullptr || src->pos >= src->data.size() || size == 0)
        return 0;
    const std::size_t avail = src->data.size() - src->pos;
    const std::size_t want = size * nmemb;
    const std::size_t n = std::min(avail, want);
    std::memcpy(ptr, src->data.data() + src->pos, n);
    src->pos += n;
    return n / size;
}

int mem_ogg_seek(void *datasource, ogg_int64_t offset, int whence) {
    auto *src = static_cast<MemOggSource *>(datasource);
    if (src == nullptr)
        return -1;
    std::int64_t next = 0;
    if (whence == SEEK_SET)
        next = offset;
    else if (whence == SEEK_CUR)
        next = static_cast<std::int64_t>(src->pos) + offset;
    else if (whence == SEEK_END)
        next = static_cast<std::int64_t>(src->data.size()) + offset;
    else
        return -1;
    if (next < 0 || static_cast<std::size_t>(next) > src->data.size())
        return -1;
    src->pos = static_cast<std::size_t>(next);
    return 0;
}

int mem_ogg_close(void *) {
    return 0;
}

long mem_ogg_tell(void *datasource) {
    auto *src = static_cast<MemOggSource *>(datasource);
    return src ? static_cast<long>(src->pos) : -1;
}

struct VoiceStream {
    OggVorbis_File vf{};
    MemOggSource mem{};
    bool uses_mem{};
    bool opened{};
    bool finished{};
    int src_rate{44100};
    int src_ch{1};
    double src_pos_frac{};
    int16_t pcm_buf[2048]{}; // ~46 ms interleaved source frames
    int pcm_frames{};
    int pcm_idx{};
    float duration_sec{};

    ~VoiceStream() {
        if (opened)
            ov_clear(&vf);
    }
};

VoiceStream *g_voice_stream = nullptr;
SDL_mutex *g_voice_mtx = nullptr;

inline void ensure_voice_mutex() {
    if (g_voice_mtx == nullptr)
        g_voice_mtx = SDL_CreateMutex();
}

struct VoiceLock {
    VoiceLock() {
        ensure_voice_mutex();
        if (g_voice_mtx != nullptr)
            SDL_LockMutex(g_voice_mtx);
    }
    ~VoiceLock() {
        if (g_voice_mtx != nullptr)
            SDL_UnlockMutex(g_voice_mtx);
    }
};

int clamp_s16(int v) {
    if (v > 32767)
        return 32767;
    if (v < -32768)
        return -32768;
    return v;
}

void mix_voice_stream_into(std::int16_t *out, int out_frames, int out_ch, int out_rate) {
    VoiceStream *vs = g_voice_stream;
    if (vs == nullptr || !vs->opened || vs->finished || out_ch <= 0 || out_rate <= 0)
        return;

    const int vol_q15 = g_voice_vol_q15.load(std::memory_order_relaxed);
    const double step = static_cast<double>(vs->src_rate) / static_cast<double>(out_rate);

    auto refill = [&]() -> bool {
        int section = 0;
        const int max_bytes = static_cast<int>(sizeof(vs->pcm_buf));
        const long got =
            ov_read(&vs->vf, reinterpret_cast<char *>(vs->pcm_buf), max_bytes, 0, 2, 1, &section);
        if (got <= 0) {
            vs->finished = true;
            return false;
        }
        vs->pcm_frames = static_cast<int>(got) / (vs->src_ch * 2);
        vs->pcm_idx = 0;
        return vs->pcm_frames > 0;
    };

    for (int i = 0; i < out_frames; ++i) {
        if (vs->pcm_idx >= vs->pcm_frames && !refill())
            break;
        const int idx = vs->pcm_idx;
        const int l = vs->pcm_buf[idx * vs->src_ch];
        const int r = (vs->src_ch >= 2) ? vs->pcm_buf[idx * vs->src_ch + 1] : l;

        if (vol_q15 > 0) {
            const int sl = (l * vol_q15) >> 15;
            const int sr = (r * vol_q15) >> 15;
            out[i * out_ch] = static_cast<std::int16_t>(clamp_s16(out[i * out_ch] + sl));
            if (out_ch >= 2)
                out[i * out_ch + 1] = static_cast<std::int16_t>(clamp_s16(out[i * out_ch + 1] + sr));
        }

        vs->src_pos_frac += step;
        const int adv = static_cast<int>(vs->src_pos_frac);
        if (adv > 0) {
            vs->src_pos_frac -= static_cast<double>(adv);
            vs->pcm_idx += adv;
        }
    }
}

void postmix_spectrum_cb(void *, Uint8 *stream, int len) {
    if (stream == nullptr || len <= 0)
        return;
    if (g_mix_fmt != AUDIO_S16SYS && g_mix_fmt != AUDIO_S16LSB)
        return;
    if (g_mix_channels <= 0)
        return;
    const int bytes_per_frame = g_mix_channels * static_cast<int>(sizeof(std::int16_t));
    const int frames = len / bytes_per_frame;
    auto *pcm = reinterpret_cast<std::int16_t *>(stream);
    if (g_voice_mtx != nullptr) {
        SDL_LockMutex(g_voice_mtx);
        mix_voice_stream_into(pcm, frames, g_mix_channels, g_mix_freq);
        SDL_UnlockMutex(g_voice_mtx);
    }
    audio_spectrum_feed_pcm(pcm, frames, g_mix_channels, g_mix_freq);
}

VoiceStream *open_voice_stream_from_mem(std::vector<std::uint8_t> &&bytes) {
    if (bytes.empty())
        return nullptr;
    auto *vs = new VoiceStream();
    vs->mem.data = std::move(bytes);
    vs->mem.pos = 0;
    vs->uses_mem = true;
    ov_callbacks cb{mem_ogg_read, mem_ogg_seek, mem_ogg_close, mem_ogg_tell};
    if (ov_open_callbacks(&vs->mem, &vs->vf, nullptr, 0, cb) != 0) {
        delete vs;
        return nullptr;
    }
    vorbis_info *vi = ov_info(&vs->vf, -1);
    if (vi == nullptr || vi->rate <= 0 || vi->channels <= 0) {
        ov_clear(&vs->vf);
        delete vs;
        return nullptr;
    }
    vs->opened = true;
    vs->src_rate = static_cast<int>(vi->rate);
    vs->src_ch = std::min(2, vi->channels);
    const double dur = ov_time_total(&vs->vf, -1);
    vs->duration_sec = (dur > 0.0) ? static_cast<float>(dur) : 0.f;
    return vs;
}

VoiceStream *open_voice_stream_from_file(const std::string &path) {
    auto *vs = new VoiceStream();
    if (ov_fopen(path.c_str(), &vs->vf) != 0) {
        delete vs;
        return nullptr;
    }
    vorbis_info *vi = ov_info(&vs->vf, -1);
    if (vi == nullptr || vi->rate <= 0 || vi->channels <= 0) {
        ov_clear(&vs->vf);
        delete vs;
        return nullptr;
    }
    vs->opened = true;
    vs->src_rate = static_cast<int>(vi->rate);
    vs->src_ch = std::min(2, vi->channels);
    const double dur = ov_time_total(&vs->vf, -1);
    vs->duration_sec = (dur > 0.0) ? static_cast<float>(dur) : 0.f;
    return vs;
}

} // namespace

void vn_audio_install_postmix() {
    Mix_QuerySpec(&g_mix_freq, &g_mix_fmt, &g_mix_channels);
    Mix_SetPostMix(postmix_spectrum_cb, nullptr);
}

void vn_audio_clear_postmix() {
    Mix_SetPostMix(nullptr, nullptr);
}

void VnEngine::apply_volumes() {
    if (!audio_ready_)
        return;
    Mix_VolumeMusic(scale_vol(textbox_prefs_.vol_master, textbox_prefs_.vol_bgm));
    Mix_Volume(kChSfx, scale_vol(textbox_prefs_.vol_master, textbox_prefs_.vol_sfx));
    Mix_Volume(kChEnvSe, scale_vol(textbox_prefs_.vol_master, textbox_prefs_.vol_sfx * 75 / 100));
    Mix_Volume(kChVoice, scale_vol(textbox_prefs_.vol_master, textbox_prefs_.vol_voice));
    const int vpct = std::max(0, std::min(100, (textbox_prefs_.vol_master * textbox_prefs_.vol_voice) / 100));
    g_voice_vol_q15.store((vpct * 32768) / 100, std::memory_order_relaxed);
}

void VnEngine::on_psp_resume() {
    stop_voice();
    if (voice_pak_.is_open())
        voice_pak_.reopen();
    const std::string saved_bgm = bgm_name_;
    if (bgm_ != nullptr) {
        Mix_HaltMusic();
        Mix_FreeMusic(bgm_);
        bgm_ = nullptr;
    }
    bgm_name_.clear();
    if (!saved_bgm.empty())
        play_bgm(saved_bgm, 0);
}

void VnEngine::stop_audio() {
    if (bgm_ != nullptr) {
        Mix_HaltMusic();
        Mix_FreeMusic(bgm_);
        bgm_ = nullptr;
        bgm_name_.clear();
    }
    if (se_ != nullptr) {
        Mix_HaltChannel(kChSfx);
        Mix_FreeChunk(se_);
        se_ = nullptr;
    }
    stop_voice();
    stop_env_se();
    audio_spectrum_reset();
    playing_label_.clear();
}

bool VnEngine::is_audio_playing() const {
    if (!audio_ready_)
        return false;
    return Mix_PlayingMusic() != 0 || Mix_Playing(kChSfx) > 0;
}

bool VnEngine::is_voice_playing() const {
    if (!audio_ready_)
        return false;
    bool playing = false;
    {
        VoiceLock lock;
        playing = (g_voice_stream != nullptr && !g_voice_stream->finished);
    }
    return playing;
}

bool VnEngine::play_file_bgm(const std::string &full_path, const std::string &label) {
    if (!audio_ready_ || full_path.empty())
        return false;
    Mix_Music *next = Mix_LoadMUS(full_path.c_str());
    if (next == nullptr)
        return false;
    stop_audio();
    bgm_ = next;
    bgm_name_ = label;
    playing_label_ = label;
    apply_volumes();
    Mix_PlayMusic(bgm_, -1);
    return true;
}

bool VnEngine::play_file_se(const std::string &full_path, const std::string &label) {
    if (!audio_ready_ || full_path.empty())
        return false;
    Mix_Chunk *chunk = Mix_LoadWAV(full_path.c_str());
    if (chunk == nullptr)
        return false;
    stop_audio();
    se_ = chunk;
    playing_label_ = label;
    apply_volumes();
    Mix_PlayChannel(kChSfx, se_, 0);
    return true;
}

void VnEngine::play_bgm(const std::string &name, int fade_ms) {
    if (!audio_ready_ || name.empty())
        return;
    const std::string key = lower_str(name);
    if (key == bgm_name_ && Mix_PlayingMusic())
        return;
    const std::string path = data_dir_ + "/bgm/" + key + ".ogg";
    Mix_Music *next = Mix_LoadMUS(path.c_str());
    if (next == nullptr)
        return;
    if (bgm_ != nullptr) {
        Mix_HaltMusic();
        Mix_FreeMusic(bgm_);
    }
    bgm_ = next;
    bgm_name_ = key;
    apply_volumes();
    if (fade_ms > 0)
        Mix_FadeInMusic(bgm_, -1, fade_ms);
    else
        Mix_PlayMusic(bgm_, -1);
}

void VnEngine::stop_bgm(int fade_ms) {
    if (!audio_ready_ || bgm_ == nullptr)
        return;
    if (fade_ms > 0)
        Mix_FadeOutMusic(fade_ms);
    else
        Mix_HaltMusic();
    bgm_name_.clear();
}

namespace {
long se_file_size(const std::string &path) {
    FILE *fp = std::fopen(path.c_str(), "rb");
    if (!fp)
        return -1;
    std::fseek(fp, 0, SEEK_END);
    const long sz = std::ftell(fp);
    std::fclose(fp);
    return sz;
}
// On PSP (32 MB RAM), Mix_LoadWAV decodes an entire OGG into PCM on the main thread.
// Skip oversized SE clips (e.g. 4 MB ringtones / 2 MB ambient loops) to avoid stalls and OOMs.
constexpr long kMaxSeOggBytes = 320L * 1024L;
} // namespace

void VnEngine::play_se(const std::string &name) {
    if (!audio_ready_ || name.empty() || skip_mode_)
        return;
    std::string key = lower_str(name);
    std::string path = data_dir_ + "/se/" + key + ".ogg";
    long sz = se_file_size(path);
    if (sz < 0 && !key.empty() && std::isdigit(static_cast<unsigned char>(key[0]))) {
        path = data_dir_ + "/se/se" + key + ".ogg";
        sz = se_file_size(path);
    }
    if (sz <= 0 || sz > kMaxSeOggBytes)
        return;
    Mix_Chunk *chunk = Mix_LoadWAV(path.c_str());
    if (chunk == nullptr)
        return;
    if (se_ != nullptr) {
        Mix_HaltChannel(kChSfx);
        Mix_FreeChunk(se_);
    }
    se_ = chunk;
    apply_volumes();
    Mix_PlayChannel(kChSfx, se_, 0);
}

void VnEngine::play_env_se(const std::string &name) {
    if (!audio_ready_ || name.empty())
        return;
    const std::string key = lower_str(name);
    if (key == env_se_name_ && Mix_Playing(kChEnvSe))
        return;
    const std::string path = data_dir_ + "/se/" + key + ".ogg";
    const long sz = se_file_size(path);
    if (sz <= 0 || sz > kMaxSeOggBytes)
        return;
    Mix_Chunk *chunk = Mix_LoadWAV(path.c_str());
    if (chunk == nullptr)
        return;
    if (env_se_chunk_ != nullptr) {
        Mix_HaltChannel(kChEnvSe);
        Mix_FreeChunk(env_se_chunk_);
    }
    env_se_chunk_ = chunk;
    env_se_name_ = key;
    apply_volumes();
    Mix_PlayChannel(kChEnvSe, env_se_chunk_, -1);
}

void VnEngine::stop_env_se() {
    if (env_se_chunk_ != nullptr) {
        Mix_HaltChannel(kChEnvSe);
        Mix_FreeChunk(env_se_chunk_);
        env_se_chunk_ = nullptr;
    }
    env_se_name_.clear();
}

void VnEngine::stop_voice() {
    VoiceStream *old = nullptr;
    {
        VoiceLock lock;
        old = g_voice_stream;
        g_voice_stream = nullptr;
    }
    delete old;
    last_voice_dur_sec_ = 0.f;
}

void VnEngine::play_voice(const std::string &name) {
    stop_voice();
    if (!audio_ready_ || name.empty() || skip_mode_)
        return;

    // Combo voice tags (e.g. "NO030011/RH030008") try each stem separated by '/'.
    std::vector<std::string> candidates;
    std::size_t pos = 0;
    while (pos <= name.size()) {
        const std::size_t slash = name.find('/', pos);
        std::string part = (slash == std::string::npos) ? name.substr(pos) : name.substr(pos, slash - pos);
        while (!part.empty() && std::isspace(static_cast<unsigned char>(part.front())))
            part.erase(part.begin());
        while (!part.empty() && std::isspace(static_cast<unsigned char>(part.back())))
            part.pop_back();
        if (!part.empty())
            candidates.push_back(lower_str(part));
        if (slash == std::string::npos)
            break;
        pos = slash + 1;
    }

    VoiceStream *next = nullptr;
    for (const std::string &key : candidates) {
        std::vector<std::uint8_t> raw;
        if (voice_pak_.is_open() && voice_pak_.read(key, raw)) {
            next = open_voice_stream_from_mem(std::move(raw));
        }
        if (next == nullptr) {
            next = open_voice_stream_from_file(data_dir_ + "/voice/" + key + ".ogg");
        }
        if (next != nullptr)
            break;
    }
    if (next == nullptr)
        return;

    last_voice_dur_sec_ = next->duration_sec;
    apply_volumes();
    VoiceStream *old = nullptr;
    {
        VoiceLock lock;
        old = g_voice_stream;
        g_voice_stream = next;
    }
    delete old;
}

void VnEngine::replay_voice() {
    if (!voice_.empty())
        play_voice(voice_);
    else
        show_toast("No voice file");
}

} // namespace lr
