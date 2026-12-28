#include "vn_engine.hpp"

#include "music_player.hpp"
#include "soft_ui.hpp"

#include <SDL2/SDL_image.h>
#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>

namespace lr {
namespace {

constexpr int kScreenW = 480;
constexpr int kScreenH = 272;
constexpr std::size_t kMaxBacklog = 48;
constexpr std::size_t kMaxRollback = 32;
constexpr int kChSfx = 0;
constexpr int kChVoice = 1;
constexpr int kChEnvSe = 2;

enum Opcode : std::uint8_t {
    OP_TEXT = 1,
    OP_HITRET = 2,
    OP_CG = 3,
    OP_CHAR = 4,
    OP_CLEAR_CHAR = 5,
    OP_UPDATE = 6,
    OP_BGM = 7,
    OP_STOP_BGM = 8,
    OP_SE = 9,
    OP_STOP_SE = 10,
    OP_BLACKOUT = 11,
    OP_CHANGE = 12,
    OP_WAIT = 13,
    OP_EYECATCH = 14,
    OP_HIDE = 15,
    OP_ADD_SELECT = 16,
    OP_START_SELECT = 17,
    OP_ON_FLAG = 18,
    OP_ON_GLOBAL_FLAG = 19,
    OP_IF = 20,
    OP_JUMP = 21,
    OP_FLASH = 22,
    OP_ENV_SE = 23,
    OP_STOP_ENV_SE = 24,
    OP_MOVE = 25,
    OP_META_SET = 30,
    OP_META_CLEAR = 31,
    OP_LEAVE = 26,
    OP_CAMERA = 27,
    OP_TONE = 28,
};

std::string lower_str(std::string s) {
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::uint16_t rd16(const std::uint8_t *p) {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8u));
}
std::uint32_t rd32(const std::uint8_t *p) {
    return rd16(p) | (std::uint32_t{rd16(p + 2)} << 16u);
}

void fill(SDL_Renderer *r, int x, int y, int w, int h, std::uint8_t cr, std::uint8_t cg, std::uint8_t cb,
          std::uint8_t ca) {
    SDL_Rect rect{x, y, w, h};
    SDL_SetRenderDrawColor(r, cr, cg, cb, ca);
    SDL_RenderFillRect(r, &rect);
}

bool read_file_bytes(const std::string &path, std::vector<std::uint8_t> &out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
        return false;
    const std::streamsize size = in.tellg();
    if (size <= 0)
        return false;
    out.resize(static_cast<std::size_t>(size));
    in.seekg(0);
    return static_cast<bool>(in.read(reinterpret_cast<char *>(out.data()), size));
}

bool parse_color_name(const std::string &name, SDL_Color &out) {
    const std::string key = lower_str(name);
    if (key == "black") {
        out = SDL_Color{0, 0, 0, 255};
        return true;
    }
    if (key == "white") {
        out = SDL_Color{255, 255, 255, 255};
        return true;
    }
    int r = 0, g = 0, b = 0;
    if (std::sscanf(key.c_str(), "%d,%d,%d", &r, &g, &b) == 3) {
        out = SDL_Color{static_cast<std::uint8_t>(std::max(0, std::min(255, r))),
                        static_cast<std::uint8_t>(std::max(0, std::min(255, g))),
                        static_cast<std::uint8_t>(std::max(0, std::min(255, b))), 255};
        return true;
    }
    return false;
}

std::string now_timestamp() {
    const std::time_t t = std::time(nullptr);
    std::tm *lt = std::localtime(&t);
    if (lt == nullptr)
        return "";
    char buf[64];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d", lt->tm_year + 1900, lt->tm_mon + 1,
                  lt->tm_mday, lt->tm_hour, lt->tm_min);
    return buf;
}

std::string sanitize_single_line(std::string s, std::size_t max_len) {
    for (char &c : s) {
        if (c == '\r' || c == '\n' || c == '\t')
            c = ' ';
    }
    if (s.size() > max_len)
        s = s.substr(0, max_len - 2) + "..";
    return s;
}

std::string slot_path(const std::string &data_dir, int slot) {
    return data_dir + "/save_" + std::to_string(slot) + ".dat";
}

bool read_save_file(const std::string &path, SaveState &out) {
    std::ifstream in(path);
    if (!in)
        return false;
    out = SaveState{};
    if (!std::getline(in, out.scenario))
        return false;
    while (!out.scenario.empty() && (out.scenario.back() == '\r' || out.scenario.back() == '\n'))
        out.scenario.pop_back();
    if (out.scenario.empty())
        return false;
    std::string pc_line;
    if (!std::getline(in, pc_line))
        return false;
    out.pc = static_cast<std::size_t>(std::strtoull(pc_line.c_str(), nullptr, 10));
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
            line.pop_back();
        if (line.rfind("T ", 0) == 0)
            out.timestamp = line.substr(2);
        else if (line.rfind("N ", 0) == 0)
            out.speaker = line.substr(2);
        else if (line.rfind("L ", 0) == 0)
            out.snippet = line.substr(2);
        else if (line.rfind("B ", 0) == 0)
            out.bg_name = line.substr(2);
        else if (line.rfind("S ", 0) == 0)
            out.play_seconds = static_cast<std::uint64_t>(std::strtoull(line.c_str() + 2, nullptr, 10));
        else if (line.rfind("F ", 0) == 0)
            out.flags.push_back(std::atoi(line.c_str() + 2));
    }
    return true;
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
    int16_t pcm_buf[2048]{}; // decoded interleaved source frames (~46 ms)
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

static int clamp_s16(int v) {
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

// Luminous Series sprite IDs are "c<char><outfit>_<expr><size>" (e.g. ca01_01m, ca02_01l).
// Matching on the 2-char character code prevents old outfits/poses from sticking underneath.
std::string char_slot_key(const std::string &name) {
    if (name.size() >= 2 && name[0] == 'c' && std::isalpha(static_cast<unsigned char>(name[1]))) {
        return name.substr(0, 2);
    }
    return name.substr(0, std::min<std::size_t>(4, name.size()));
}

// Map Luminous Series Japanese script names (used in CLEAR_CHAR / MOVE) to 2-char sprite prefixes.
std::string resolve_char_slot_key(const std::string &id) {
    static const struct {
        const char *jp;
        const char *prefix;
    } kJpMap[] = {
        {"\xE7\xA9\xB9", "ca"},                         // 穹 (Sora)
        {"\xE5\xA5\x88\xE7\xB7\x92", "cb"},             // 奈緒 (Nao)
        {"\xE7\x91\x9B", "cc"},                         // 瑛 (Akira)
        {"\xE4\xB8\x80\xE8\x91\x89", "cd"},             // 一葉 (Kazuha)
        {"\xE5\x88\x9D\xE4\xBD\xB3", "ce"},             // 初佳 (Motoka)
        {"\xE4\xBA\xAE\xE5\xB9\xB3", "cf"},             // 亮平 (Ryouhei)
        {"\xE3\x82\x84\xE3\x81\xB2\xE3\x82\x8D", "cg"}, // やひろ (Yahiro)
        {"\xE6\xA2\xA2", "ch"},                         // 梢 (Kozue / Class Rep)
        {"\xE9\x9A\x86\xE4\xB9\x8B", "cj"},             // 隆之 (Yamanashi)
        {"\xE7\xB9\x81\xE6\xB2\xBB", "ck"},             // 繁治 (Kazuha's Father)
    };
    for (const auto &m : kJpMap) {
        if (id == m.jp)
            return m.prefix;
    }
    return char_slot_key(lower_str(id));
}

// Measure transparent rows below the lowest opaque pixel so cut-off bust sprites sit flush to the bottom
// edge.
int measure_surface_bottom_pad(SDL_Surface *surf) {
    if (surf == nullptr || surf->w <= 0 || surf->h <= 0)
        return 0;
    if (!SDL_ISPIXELFORMAT_ALPHA(surf->format->format))
        return 0;
    SDL_Surface *rgba = (surf->format->format == SDL_PIXELFORMAT_RGBA32)
                            ? nullptr
                            : SDL_ConvertSurfaceFormat(surf, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_Surface *src = (rgba != nullptr) ? rgba : surf;
    int last_solid = src->h - 1;
    bool found = false;
    if (SDL_LockSurface(src) == 0) {
        const auto *base = static_cast<const std::uint8_t *>(src->pixels);
        const int min_y = std::max(0, src->h - 40);
        for (int y = src->h - 1; y >= min_y; --y) {
            const std::uint8_t *row =
                base + static_cast<std::size_t>(y) * static_cast<std::size_t>(src->pitch);
            for (int x = 0; x < src->w; ++x) {
                if (row[x * 4 + 3] > 24u) {
                    last_solid = y;
                    found = true;
                    break;
                }
            }
            if (found)
                break;
        }
        SDL_UnlockSurface(src);
    }
    if (rgba != nullptr)
        SDL_FreeSurface(rgba);
    if (!found)
        return 0;
    return std::max(0, (src->h - 1) - last_solid);
}

bool is_event_cg_name(const std::string &lower_name) {
    if (lower_name.size() >= 2 && lower_name[0] == 'e' &&
        std::isalpha(static_cast<unsigned char>(lower_name[1]))) {
        return true;
    }
    return lower_name.rfind("sp", 0) == 0;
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

std::string format_playtime(std::uint64_t seconds) {
    const unsigned long long h = static_cast<unsigned long long>(seconds / 3600u);
    const unsigned long long m = static_cast<unsigned long long>((seconds % 3600u) / 60u);
    const unsigned long long s = static_cast<unsigned long long>(seconds % 60u);
    char buf[48];
    if (h > 0)
        std::snprintf(buf, sizeof buf, "%llu:%02llu:%02llu", h, m, s);
    else
        std::snprintf(buf, sizeof buf, "%02llu:%02llu", m, s);
    return buf;
}

std::string to_ascii_safe(const std::string &utf8) {
    std::string out;
    out.reserve(utf8.size());
    for (std::size_t i = 0; i < utf8.size();) {
        const unsigned char c = static_cast<unsigned char>(utf8[i]);
        if (c < 0x80u) {
            out += (c == '\r' || c == '\t') ? ' ' : static_cast<char>(c);
            ++i;
            continue;
        }
        std::uint32_t cp = 0;
        std::size_t len = 1;
        if ((c & 0xE0u) == 0xC0u && i + 1 < utf8.size()) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu);
            len = 2;
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < utf8.size()) {
            cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu);
            len = 3;
        } else if ((c & 0xF8u) == 0xF0u && i + 3 < utf8.size()) {
            len = 4;
        }
        switch (cp) {
        case 0x2018u:
        case 0x2019u:
            out += '\'';
            break;
        case 0x201Cu:
        case 0x201Du:
            out += '"';
            break;
        case 0x2013u:
        case 0x2014u:
            out += '-';
            break;
        case 0x2026u:
            out += "...";
            break;
        case 0x00A0u:
        case 0x3000u:
            out += ' ';
            break;
        default:
            if (cp >= 0x00A1u && cp <= 0x00FFu) {
                // Keep Latin-1 printable characters (Spanish accents, ñ, ¿, ¡, etc.) as valid UTF-8.
                out += static_cast<char>(0xC0u | (cp >> 6));
                out += static_cast<char>(0x80u | (cp & 0x3Fu));
            } else if (cp < 0x3000u) {
                out += '?';
            }
            break;
        }
        i += len;
    }
    return out;
}

static std::size_t utf8_snap_len(const std::string &s, std::size_t budget) {
    if (budget >= s.size())
        return s.size();
    std::size_t n = budget;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0u) == 0x80u)
        --n;
    return n;
}

std::vector<std::string> wrap_text(const std::string &text, std::size_t max_cols) {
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
        if (cur.empty())
            cur = word;
        else if (cur.size() + 1 + word.size() <= max_cols)
            cur += ' ' + word;
        else {
            lines.push_back(cur);
            cur = word;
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
    return lines;
}

VnEngine::VnEngine(SDL_Renderer *renderer, const std::string &data_dir)
    : renderer_(renderer), data_dir_(data_dir) {
    IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
#ifdef __PSP__
    constexpr int kAudioChunk = 4096; // 92 ms cushion on single-core 333 MHz PSP (zero BGM crackle!)
#else
    constexpr int kAudioChunk = 2048;
#endif
    if (Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, kAudioChunk) == 0) {
        audio_ready_ = true;
        Mix_AllocateChannels(4);
        Mix_QuerySpec(&g_mix_freq, &g_mix_fmt, &g_mix_channels);
        Mix_SetPostMix(postmix_spectrum_cb, nullptr);
    }
    voice_pak_.open(data_dir_ + "/voice.pak");
    std::ifstream order(data_dir_ + "/scripts/order.txt");
    for (std::string line; std::getline(order, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' '))
            line.pop_back();
        if (!line.empty())
            scenarios_.push_back(line);
    }
    load_global_data();
    load_read_hashes();
    meta_.load(data_dir_);
    apply_volumes();
}

VnEngine::~VnEngine() {
    stop_voice();
    if (dirty_global_)
        save_global_data();
    save_read_hashes();
    stop_audio();
    clear_prev_bg();
    if (bg_texture_ != nullptr)
        SDL_DestroyTexture(bg_texture_);
    clear_char_textures();
    if (audio_ready_) {
        Mix_SetPostMix(nullptr, nullptr);
        Mix_CloseAudio();
    }
    IMG_Quit();
}

void VnEngine::set_textbox_prefs(const TextBoxPrefs &prefs) {
    textbox_prefs_ = prefs;
    apply_volumes();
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

bool VnEngine::is_cg_seen(const std::string &stem) const {
    return seen_cgs_.count(lower_str(stem)) > 0;
}

bool VnEngine::is_scenario_visited(const std::string &stem) const {
    return visited_scenarios_.count(lower_str(stem)) > 0;
}

void VnEngine::show_toast(const std::string &msg, float duration) {
    toast_msg_ = msg;
    toast_until_ = last_elapsed_ + duration;
}

void VnEngine::tick_playtime(float elapsed) {
    if (last_playtime_tick_ < 0.f) {
        last_playtime_tick_ = elapsed;
        return;
    }
    if (elapsed - last_playtime_tick_ >= 1.0f) {
        const std::uint64_t delta = static_cast<std::uint64_t>(elapsed - last_playtime_tick_);
        play_seconds_ += delta;
        last_playtime_tick_ += static_cast<float>(delta);
        dirty_global_ = true;
    }
}

std::uint64_t VnEngine::hash_line(const std::string &scenario, std::size_t pc,
                                  const std::string &line) const {
    std::uint64_t h = 14695981039346656037ull;
    auto mix = [&](const std::string &s) {
        for (unsigned char c : s) {
            h ^= c;
            h *= 1099511628211ull;
        }
        h ^= 0xFFu;
        h *= 1099511628211ull;
    };
    mix(lower_str(scenario));
    mix(std::to_string(pc));
    mix(line);
    return h;
}

void VnEngine::mark_line_read(const std::string &scenario, std::size_t pc, const std::string &line) {
    if (line.empty())
        return;
    const std::uint64_t h = hash_line(scenario, pc, line);
    cur_line_was_read_ = (read_hashes_.count(h) > 0);
    if (!cur_line_was_read_)
        read_hashes_.insert(h);
}

const std::string &VnEngine::str(std::uint32_t id) const {
    static const std::string kEmpty;
    return id < strings_.size() ? strings_[id] : kEmpty;
}

std::string VnEngine::resolve_scenario_name(const std::string &name) const {
    const std::string key = lower_str(name);
    for (const std::string &s : scenarios_) {
        if (lower_str(s) == key)
            return s;
    }
    return name;
}

bool VnEngine::eval_condition(const std::string &raw_expr) const {
    std::string expr = raw_expr;
    bool negate = false;
    while (!expr.empty() && std::isspace(static_cast<unsigned char>(expr.front())))
        expr.erase(expr.begin());
    while (!expr.empty() && std::isspace(static_cast<unsigned char>(expr.back())))
        expr.pop_back();
    if (!expr.empty() && expr.front() == '!') {
        negate = true;
        expr.erase(expr.begin());
    }
    bool res = false;
    const std::string low = lower_str(expr);
    if (low.find("isrecollect") != std::string::npos) {
        res = false;
    } else if (low.find("chkglobalflagon") != std::string::npos) {
        const std::size_t lp = low.find('(');
        res = global_flags_.count((lp != std::string::npos) ? std::atoi(low.c_str() + lp + 1) : 0) > 0;
    } else if (low.find("chkflagon") != std::string::npos) {
        const std::size_t lp = low.find('(');
        res = flags_.count((lp != std::string::npos) ? std::atoi(low.c_str() + lp + 1) : 0) > 0;
    } else if (low.find("chkselect") != std::string::npos) {
        const std::size_t lp = low.find('(');
        res = (last_select_ == ((lp != std::string::npos) ? std::atoi(low.c_str() + lp + 1) : 0));
    }
    return negate ? !res : res;
}

void VnEngine::push_backlog(const std::string &speaker, const std::string &voice, const std::string &line,
                            const std::string &scenario, std::size_t pc) {
    if (line.empty())
        return;
    // Deduplicate against recent entries so jumps/reloads never repeat the same dialogue line.
    const std::size_t start = (backlog_.size() > 16u) ? (backlog_.size() - 16u) : 0u;
    for (std::size_t i = backlog_.size(); i > start; --i) {
        const BacklogEntry &prev = backlog_[i - 1u];
        if (prev.scenario == scenario && prev.pc == pc)
            return;
    }
    backlog_.push_back(BacklogEntry{speaker, voice, line, scenario, pc});
    if (backlog_.size() > kMaxBacklog)
        backlog_.erase(backlog_.begin());
}

void VnEngine::capture_rollback() {
    if (current_scenario_.empty() || line_.empty())
        return;
    RollbackSnapshot snap;
    snap.scenario = current_scenario_;
    snap.pc = pc_;
    snap.speaker = speaker_;
    snap.voice = voice_;
    snap.line = line_;
    snap.bg_name = bg_name_;
    snap.blackout = blackout_;
    snap.bgm_name = bgm_name_;
    snap.env_se_name = env_se_name_;
    snap.tone_type = tone_type_;
    snap.flags = flags_;
    for (const CharSlot &c : chars_) {
        if (!c.leaving)
            snap.chars.push_back(SnapshotChar{c.file, c.x, c.y, c.order});
    }
    rollback_stack_.push_back(std::move(snap));
    if (rollback_stack_.size() > kMaxRollback)
        rollback_stack_.erase(rollback_stack_.begin());
}

bool VnEngine::restore_snapshot(const RollbackSnapshot &snap) {
    flags_ = snap.flags;
    if (snap.scenario != current_scenario_) {
        if (!load_scenario(snap.scenario, 0))
            return false;
    }
    pc_ = std::min(snap.pc, ops_.size());
    speaker_ = snap.speaker;
    voice_ = snap.voice;
    line_ = snap.line;
    blackout_ = snap.blackout;
    tone_type_ = snap.tone_type;
    if (!snap.bg_name.empty())
        set_bg(snap.bg_name, false);
    clear_char_textures();
    for (const SnapshotChar &sc : snap.chars)
        set_char(sc.file, sc.x, sc.y, sc.order, false);
    if (snap.bgm_name.empty())
        stop_bgm(0);
    else
        play_bgm(snap.bgm_name, 0);
    if (snap.env_se_name.empty())
        stop_env_se();
    else
        play_env_se(snap.env_se_name);
    if (!voice_.empty())
        play_voice(voice_);
    choosing_ = false;
    pending_choices_.clear();
    waiting_ = true;
    line_fully_shown_ = true;
    line_done_elapsed_ = last_elapsed_;
    return true;
}

void VnEngine::rollback() {
    if (rollback_stack_.size() <= 1) {
        show_toast("Start of history");
        return;
    }
    rollback_stack_.pop_back(); // remove current
    const RollbackSnapshot target = rollback_stack_.back();
    skip_mode_ = false;
    auto_mode_ = false;
    restore_snapshot(target);
    show_toast("Rolled back");
}

void VnEngine::clear_char_textures() {
    for (CharSlot &slot : chars_) {
        if (slot.texture != nullptr)
            SDL_DestroyTexture(slot.texture);
    }
    chars_.clear();
}

void VnEngine::clear_prev_bg() {
    if (prev_bg_texture_ != nullptr) {
        SDL_DestroyTexture(prev_bg_texture_);
        prev_bg_texture_ = nullptr;
    }
    prev_bg_tex_w_ = 0;
    prev_bg_tex_h_ = 0;
    bg_fade_active_ = false;
}

void VnEngine::release_vram() {
    if (vram_released_)
        return;
    vram_released_ = true;
    clear_prev_bg();
    if (bg_texture_ != nullptr) {
        SDL_DestroyTexture(bg_texture_);
        bg_texture_ = nullptr;
    }
    bg_tex_w_ = 0;
    bg_tex_h_ = 0;
    for (CharSlot &slot : chars_) {
        if (slot.texture != nullptr) {
            SDL_DestroyTexture(slot.texture);
            slot.texture = nullptr;
        }
    }
}

void VnEngine::restore_vram() {
    if (!vram_released_)
        return;
    vram_released_ = false;
    if (!bg_is_solid_ && !bg_name_.empty() && bg_texture_ == nullptr) {
        load_bg_into_slot(bg_texture_, bg_tex_w_, bg_tex_h_, bg_name_);
    }
    for (CharSlot &slot : chars_) {
        if (slot.texture != nullptr || slot.file.empty())
            continue;
        const std::string path = data_dir_ + "/char/" + slot.file + ".png";
        SDL_Surface *surf = IMG_Load(path.c_str());
        if (surf != nullptr) {
            slot.texture = SDL_CreateTextureFromSurface(renderer_, surf);
            if (slot.texture != nullptr)
                SDL_SetTextureBlendMode(slot.texture, SDL_BLENDMODE_BLEND);
            slot.w = surf->w;
            slot.h = surf->h;
            slot.bottom_pad = measure_surface_bottom_pad(surf);
            SDL_FreeSurface(surf);
        }
    }
}

void VnEngine::load_bg_into_slot(SDL_Texture *&tex, int &tw, int &th, const std::string &key) {
    const std::string path = data_dir_ + "/bg/" + key + ".png";
    SDL_Surface *surf = IMG_Load(path.c_str());
    if (surf == nullptr)
        return;
    if (tex == nullptr || tw != surf->w || th != surf->h) {
        if (tex != nullptr)
            SDL_DestroyTexture(tex);
        tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, surf->w,
                                surf->h);
        if (tex != nullptr) {
            SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
            tw = surf->w;
            th = surf->h;
        } else {
            tw = 0;
            th = 0;
        }
    }
    if (tex != nullptr) {
        void *dst_pixels = nullptr;
        int dst_pitch = 0;
        if (SDL_LockTexture(tex, nullptr, &dst_pixels, &dst_pitch) == 0) {
            SDL_ConvertPixels(surf->w, surf->h, surf->format->format, surf->pixels, surf->pitch,
                              SDL_PIXELFORMAT_ABGR8888, dst_pixels, dst_pitch);
            SDL_UnlockTexture(tex);
        }
    }
    SDL_FreeSurface(surf);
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

bool VnEngine::has_save_file() const {
    std::ifstream in(data_dir_ + "/save.dat");
    return static_cast<bool>(in);
}

void VnEngine::trigger_flash(const std::string &color_str, int duration_ms) {
    if (!textbox_prefs_.screen_effects || skip_mode_)
        return;
    SDL_Color col{255, 255, 255, 255};
    parse_color_name(color_str, col);
    flash_color_ = col;
    const float mul = effects_speed_mul(textbox_prefs_.effects_speed);
    flash_dur_ = std::max(0.10f, std::min(2.0f, static_cast<float>(duration_ms) / 1000.f * mul));
    flash_start_ = last_elapsed_;
    flash_active_ = true;
}

void VnEngine::set_bg(const std::string &name, bool allow_fade) {
    if (name.empty())
        return;
    const std::string key = lower_str(name);
    if (key == bg_name_ && (bg_texture_ != nullptr || bg_is_solid_ || vram_released_))
        return;

    auto start_bg_fade = [&]() {
        if (!allow_fade || !textbox_prefs_.screen_effects || skip_mode_ || vram_released_) {
            clear_prev_bg();
            return;
        }
        // Swap the two reusable streaming BG slots — ZERO VRAM allocation/destruction churn!
        std::swap(prev_bg_texture_, bg_texture_);
        std::swap(prev_bg_tex_w_, bg_tex_w_);
        std::swap(prev_bg_tex_h_, bg_tex_h_);
        prev_bg_solid_ = bg_solid_;
        prev_bg_is_solid_ = bg_is_solid_;
        bg_fade_start_ = last_elapsed_;
        bg_fade_dur_ = 0.38f * effects_speed_mul(textbox_prefs_.effects_speed);
        bg_fade_active_ = true;
    };

    SDL_Color solid{};
    if (parse_color_name(key, solid)) {
        start_bg_fade();
        bg_solid_ = solid;
        bg_is_solid_ = true;
        bg_name_ = key;
        blackout_ = false;
        return;
    }

    if (seen_cgs_.insert(key).second)
        dirty_global_ = true;
    if (vram_released_) {
        bg_is_solid_ = false;
        bg_name_ = key;
        blackout_ = false;
        return;
    }
    start_bg_fade();
    load_bg_into_slot(bg_texture_, bg_tex_w_, bg_tex_h_, key);
    bg_is_solid_ = false;
    bg_name_ = key;
    blackout_ = false;
}

void VnEngine::set_char(const std::string &name, int x, int y, int order, bool allow_fade) {
    if (name.empty())
        return;
    const std::string key = lower_str(name);
    const std::string path = data_dir_ + "/char/" + key + ".png";
    SDL_Surface *surf = IMG_Load(path.c_str());
    if (surf == nullptr)
        return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(renderer_, surf);
    const int w = surf->w, h = surf->h;
    const int bottom_pad = measure_surface_bottom_pad(surf);
    SDL_FreeSurface(surf);
    if (tex == nullptr)
        return;
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);

    const float fade_t = (allow_fade && textbox_prefs_.screen_effects && !skip_mode_) ? last_elapsed_ : -1.f;
    const std::string slot_key = char_slot_key(key);
    for (CharSlot &slot : chars_) {
        if (char_slot_key(slot.file) == slot_key) {
            // Preserve existing stage position when an expression swap passes x=0 / y=0.
            const int eff_x = (x == 0 && slot.x != 0) ? slot.x : x;
            const int eff_y = (y == 0 && slot.y != 0) ? slot.y : y;
            if (slot.texture != nullptr)
                SDL_DestroyTexture(slot.texture);
            slot = CharSlot{key,    tex,   eff_x, eff_y, w,     h,    bottom_pad, order,
                            fade_t, eff_x, eff_y, eff_x, eff_y, -1.f, 0.5f,       false};
            std::sort(chars_.begin(), chars_.end(),
                      [](const CharSlot &a, const CharSlot &b) { return a.order < b.order; });
            return;
        }
    }
    chars_.push_back(
        CharSlot{key, tex, x, y, w, h, bottom_pad, order, fade_t, x, y, x, y, -1.f, 0.5f, false});
    std::sort(chars_.begin(), chars_.end(),
              [](const CharSlot &a, const CharSlot &b) { return a.order < b.order; });
}

void VnEngine::move_char(const std::string &id, int mx, int my, int time_ms, bool leaving) {
    if (chars_.empty())
        return;
    CharSlot *target = &chars_.back();
    if (!id.empty() && id != "-1") {
        const std::string key = resolve_char_slot_key(id);
        for (CharSlot &slot : chars_) {
            if (char_slot_key(slot.file) == key) {
                target = &slot;
                break;
            }
        }
    }
    CharSlot &slot = *target;
    slot.move_from_x = slot.x;
    slot.move_from_y = slot.y;
    slot.move_to_x = slot.x + mx;
    slot.move_to_y = slot.y + my;
    slot.move_start = last_elapsed_;
    slot.move_dur = std::max(0.15f, static_cast<float>(time_ms) / 1000.f *
                                        effects_speed_mul(textbox_prefs_.effects_speed));
    slot.leaving = leaving;
}

void VnEngine::set_camera(int x, int y, int time_ms) {
    cam_from_x_ = cam_to_x_;
    cam_from_y_ = cam_to_y_;
    // Clamp subtle pan so edges never leave awkward gaps on 480x272.
    cam_to_x_ = std::max(-16, std::min(16, x / 16));
    cam_to_y_ = std::max(-10, std::min(10, y / 20));
    cam_start_ = last_elapsed_;
    cam_dur_ = std::max(0.2f, static_cast<float>(time_ms) / 1000.f *
                                  effects_speed_mul(textbox_prefs_.effects_speed));
}

void VnEngine::set_tone(const std::string &tone_type) {
    tone_type_ = lower_str(tone_type);
}

void VnEngine::clear_chars(const std::string &id) {
    if (id.empty() || id == "-1") {
        clear_char_textures();
        return;
    }
    const std::string slot_key = resolve_char_slot_key(id);
    bool removed = false;
    chars_.erase(std::remove_if(chars_.begin(), chars_.end(),
                                [&](CharSlot &slot) {
                                    if (char_slot_key(slot.file) == slot_key) {
                                        if (slot.texture != nullptr)
                                            SDL_DestroyTexture(slot.texture);
                                        removed = true;
                                        return true;
                                    }
                                    return false;
                                }),
                 chars_.end());
    (void)removed;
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

void VnEngine::play_se(const std::string &name) {
    if (!audio_ready_ || name.empty() || skip_mode_)
        return;
    std::string key = lower_str(name);
    std::string path = data_dir_ + "/se/" + key + ".ogg";
    Mix_Chunk *chunk = Mix_LoadWAV(path.c_str());
    if (chunk == nullptr && !key.empty() && std::isdigit(static_cast<unsigned char>(key[0]))) {
        path = data_dir_ + "/se/se" + key + ".ogg";
        chunk = Mix_LoadWAV(path.c_str());
    }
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

    // Support combo voice tags like "NO030011/RH030008" by trying each stem separated by '/'.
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

bool VnEngine::load_scenario(const std::string &stem, std::size_t start_pc, bool auto_run) {
    const std::string resolved = resolve_scenario_name(stem);
    std::vector<std::uint8_t> bytes;
    const std::string path = data_dir_ + "/scripts/" + resolved + ".lrvn";
    if (!read_file_bytes(path, bytes) || bytes.size() < 16u)
        return false;
    if (std::memcmp(bytes.data(), "LRVN", 4) != 0 || rd32(bytes.data() + 4) != 1u)
        return false;

    const std::uint32_t op_count = rd32(bytes.data() + 8);
    std::size_t pos = 16u;
    std::vector<Instruction> new_ops;
    new_ops.reserve(op_count);
    for (std::uint32_t i = 0; i < op_count; ++i) {
        if (pos + 4u > bytes.size())
            return false;
        Instruction ins;
        ins.opcode = bytes[pos];
        const std::uint8_t argc = bytes[pos + 1];
        pos += 4u;
        if (pos + argc * 4u > bytes.size())
            return false;
        ins.args.reserve(argc);
        for (std::uint8_t a = 0; a < argc; ++a) {
            ins.args.push_back(rd32(bytes.data() + pos));
            pos += 4u;
        }
        new_ops.push_back(std::move(ins));
    }
    if (pos + 4u > bytes.size())
        return false;
    const std::uint32_t str_count = rd32(bytes.data() + pos);
    pos += 4u;
    std::vector<std::string> new_strings;
    new_strings.reserve(str_count);
    for (std::uint32_t i = 0; i < str_count; ++i) {
        if (pos + 2u > bytes.size())
            return false;
        const std::uint16_t len = rd16(bytes.data() + pos);
        pos += 2u;
        if (pos + len > bytes.size())
            return false;
        new_strings.emplace_back(reinterpret_cast<const char *>(bytes.data() + pos), len);
        pos += len;
    }

    current_scenario_ = resolved;
    if (visited_scenarios_.insert(lower_str(resolved)).second)
        dirty_global_ = true;
    ops_ = std::move(new_ops);
    strings_ = std::move(new_strings);
    pc_ = std::min(start_pc, ops_.size());
    speaker_.clear();
    voice_.clear();
    line_.clear();
    pending_choices_.clear();
    choosing_ = false;
    choice_sel_ = 0;
    backlog_open_ = false;
    waiting_ = false;
    ended_ = false;
    ui_hidden_ = false;
    blackout_ = false;
    tone_type_.clear();
    if (start_pc == 0) {
        clear_char_textures();
        clear_prev_bg();
        flash_active_ = false;
        cam_from_x_ = cam_from_y_ = cam_to_x_ = cam_to_y_ = 0;
        cam_start_ = -1.f;
    }
    lines_since_autosave_ = 0;
    if (auto_run)
        run_until_pause();
    return true;
}

bool VnEngine::start(bool resume) {
    if (scenarios_.empty())
        return false;
    if (resume && load_state_file(data_dir_ + "/save.dat"))
        return true;
    if (meta_.c_route && !meta_.complete) {
        const std::string miyuki_hub = resolve_scenario_name("e1111a");
        if (std::find(scenarios_.begin(), scenarios_.end(), miyuki_hub) != scenarios_.end()) {
            return load_scenario(miyuki_hub, 0);
        }
    }
    const std::string prologue = resolve_scenario_name("a0001");
    if (std::find(scenarios_.begin(), scenarios_.end(), prologue) != scenarios_.end()) {
        return load_scenario(prologue, 0);
    }
    return load_scenario(scenarios_.front(), 0);
}

void VnEngine::run_until_pause() {
    while (pc_ < ops_.size() && !waiting_ && !choosing_) {
        const Instruction &ins = ops_[pc_++];
        switch (ins.opcode) {
        case OP_TEXT:
            if (ins.args.size() >= 3) {
                speaker_ = to_ascii_safe(str(ins.args[0]));
                voice_ = str(ins.args[1]);
                line_ = to_ascii_safe(str(ins.args[2]));
                mark_line_read(current_scenario_, pc_, line_);
                push_backlog(speaker_, voice_, line_, current_scenario_, pc_);
                capture_rollback();
                if (skip_mode_ && textbox_prefs_.skip_read_only && !cur_line_was_read_) {
                    skip_mode_ = false;
                    show_toast("Unread line — skip paused");
                }
                if (!voice_.empty())
                    play_voice(voice_);
                else
                    last_voice_dur_sec_ = 0.f; // Let previous voice finish on narration without skewing sync
                // Start typewriter clock on the first rendered frame AFTER audio starts playing.
                line_start_elapsed_ = -1.f;
                line_done_elapsed_ = -1.f;
                line_fully_shown_ = skip_mode_ || (text_speed_cps(textbox_prefs_.text_speed) <= 0.f);
                waiting_ = true;
            }
            break;
        case OP_CG:
            if (!ins.args.empty()) {
                const std::string cg = str(ins.args[0]);
                if (is_event_cg_name(lower_str(cg)))
                    clear_char_textures();
                set_bg(cg, true);
            }
            break;
        case OP_CHAR:
            if (ins.args.size() >= 4)
                set_char(str(ins.args[0]), std::atoi(str(ins.args[1]).c_str()),
                         std::atoi(str(ins.args[2]).c_str()), std::atoi(str(ins.args[3]).c_str()), true);
            break;
        case OP_CLEAR_CHAR:
            clear_chars(ins.args.empty() ? "" : str(ins.args[0]));
            break;
        case OP_MOVE:
            if (ins.args.size() >= 4)
                move_char(str(ins.args[0]), std::atoi(str(ins.args[1]).c_str()),
                          std::atoi(str(ins.args[2]).c_str()), std::atoi(str(ins.args[3]).c_str()), false);
            break;
        case OP_LEAVE:
            if (ins.args.size() >= 4)
                move_char(str(ins.args[0]), std::atoi(str(ins.args[1]).c_str()),
                          std::atoi(str(ins.args[2]).c_str()), std::atoi(str(ins.args[3]).c_str()), true);
            break;
        case OP_CAMERA:
            if (ins.args.size() >= 3)
                set_camera(std::atoi(str(ins.args[0]).c_str()), std::atoi(str(ins.args[1]).c_str()),
                           std::atoi(str(ins.args[2]).c_str()));
            break;
        case OP_TONE:
            if (!ins.args.empty())
                set_tone(str(ins.args[0]));
            break;
        case OP_BGM:
            if (!ins.args.empty())
                play_bgm(str(ins.args[0]), ins.args.size() >= 2 ? std::atoi(str(ins.args[1]).c_str()) : 0);
            break;
        case OP_STOP_BGM:
            stop_bgm(ins.args.empty() ? 0 : std::atoi(str(ins.args[0]).c_str()));
            break;
        case OP_SE:
            if (!ins.args.empty())
                play_se(str(ins.args[0]));
            break;
        case OP_STOP_SE:
            if (audio_ready_)
                Mix_HaltChannel(kChSfx);
            break;
        case OP_ENV_SE:
            if (!ins.args.empty())
                play_env_se(str(ins.args[0]));
            break;
        case OP_STOP_ENV_SE:
            stop_env_se();
            break;
        case OP_BLACKOUT:
            blackout_ = true;
            set_bg("black", true);
            clear_char_textures();
            break;
        case OP_FLASH:
            if (!ins.args.empty()) {
                const int ms = ins.args.size() >= 2 ? std::atoi(str(ins.args[1]).c_str()) : 300;
                trigger_flash(str(ins.args[0]), ms);
            }
            break;
        case OP_ADD_SELECT:
            if (!ins.args.empty()) {
                const std::string txt = to_ascii_safe(str(ins.args[0]));
                const std::string hint =
                    ins.args.size() >= 2 ? to_ascii_safe(str(ins.args[1])) : std::string();
                pending_choices_.push_back(ChoiceItem{txt, hint});
            }
            break;
        case OP_START_SELECT:
            if (!pending_choices_.empty()) {
                skip_mode_ = false;
                auto_mode_ = false;
                choosing_ = true;
                choice_sel_ = 0;
            }
            break;
        case OP_ON_FLAG:
            if (!ins.args.empty())
                flags_.insert(std::atoi(str(ins.args[0]).c_str()));
            break;
        case OP_ON_GLOBAL_FLAG:
            if (!ins.args.empty()) {
                global_flags_.insert(std::atoi(str(ins.args[0]).c_str()));
                dirty_global_ = true;
                save_global_data();
            }
            break;
        case OP_IF:
            if (ins.args.size() >= 2 && !eval_condition(str(ins.args[0]))) {
                const std::size_t target = static_cast<std::size_t>(std::atoi(str(ins.args[1]).c_str()));
                pc_ = std::min(target, ops_.size());
            }
            break;
        case OP_JUMP:
            if (!ins.args.empty()) {
                const std::size_t target = static_cast<std::size_t>(std::atoi(str(ins.args[0]).c_str()));
                pc_ = std::min(target, ops_.size());
            }
            break;
        case OP_CHANGE:
            if (!ins.args.empty()) {
                const std::string target = str(ins.args[0]);
                if (!target.empty() && load_scenario(target, 0)) {
                    save_progress();
                    return;
                }
            }
            break;
        case OP_HIDE:
            speaker_.clear();
            line_.clear();
            break;
        case OP_META_SET:
            if (!ins.args.empty()) {
                meta_.set_flag(str(ins.args[0]));
            }
            break;
        case OP_META_CLEAR:
            if (!ins.args.empty()) {
                meta_.clear_flag(str(ins.args[0]));
            }
            break;
        default:
            break;
        }
    }
    if (pc_ >= ops_.size() && !waiting_ && !choosing_)
        ended_ = true;
}

void VnEngine::move_choice(int delta) {
    if (!choosing_ || pending_choices_.empty())
        return;
    const int n = static_cast<int>(pending_choices_.size());
    choice_sel_ = (choice_sel_ + delta + n) % n;
}

void VnEngine::toggle_backlog() {
    backlog_open_ = !backlog_open_;
    if (backlog_open_)
        backlog_sel_ = backlog_.empty() ? 0 : static_cast<int>(backlog_.size()) - 1;
}

void VnEngine::scroll_backlog(int delta) {
    if (!backlog_open_ || backlog_.empty())
        return;
    const int n = static_cast<int>(backlog_.size());
    backlog_sel_ = std::max(0, std::min(n - 1, backlog_sel_ + delta));
}

void VnEngine::backlog_confirm() {
    if (!backlog_open_ || backlog_.empty())
        return;
    const BacklogEntry &e = backlog_[static_cast<std::size_t>(backlog_sel_)];
    // Try jumping straight to the matching rollback snapshot first; otherwise replay voice & close.
    for (int i = static_cast<int>(rollback_stack_.size()) - 1; i >= 0; --i) {
        if (rollback_stack_[static_cast<std::size_t>(i)].scenario == e.scenario &&
            rollback_stack_[static_cast<std::size_t>(i)].pc == e.pc) {
            const RollbackSnapshot snap = rollback_stack_[static_cast<std::size_t>(i)];
            backlog_open_ = false;
            restore_snapshot(snap);
            show_toast("Jumped to line");
            return;
        }
    }
    if (!e.voice.empty()) {
        play_voice(e.voice);
        show_toast("Replaying voice");
    } else {
        backlog_open_ = false;
    }
}

void VnEngine::advance() {
    if (backlog_open_) {
        backlog_confirm();
        return;
    }
    if (ui_hidden_) {
        ui_hidden_ = false;
        return;
    }
    if (choosing_) {
        last_select_ = choice_sel_ + 1;
        pending_choices_.clear();
        choosing_ = false;
        run_until_pause();
        save_progress();
        return;
    }
    if (ended_) {
        step_scenario(1);
        return;
    }
    if (waiting_ && !line_fully_shown_) {
        line_fully_shown_ = true;
        line_done_elapsed_ = last_elapsed_;
        return;
    }
    waiting_ = false;
    run_until_pause();
    if (++lines_since_autosave_ >= 10) {
        lines_since_autosave_ = 0;
        save_progress();
    }
}

void VnEngine::step_scenario(int delta) {
    if (scenarios_.empty())
        return;
    int idx = 0;
    for (std::size_t i = 0; i < scenarios_.size(); ++i) {
        if (scenarios_[i] == current_scenario_) {
            idx = static_cast<int>(i);
            break;
        }
    }
    idx = (idx + delta + static_cast<int>(scenarios_.size())) % static_cast<int>(scenarios_.size());
    stop_audio();
    clear_prev_bg();
    clear_char_textures();
    flash_active_ = false;
    cam_from_x_ = cam_from_y_ = cam_to_x_ = cam_to_y_ = 0;
    cam_start_ = -1.f;
    pending_choices_.clear();
    choosing_ = false;
    skip_mode_ = false;
    load_scenario(scenarios_[static_cast<std::size_t>(idx)], 0);
    save_progress();
}

void VnEngine::ensure_cg_index() {
    if (cg_index_built_)
        return;
    cg_index_built_ = true;
    std::vector<std::uint8_t> bytes;
    for (const std::string &sc : scenarios_) {
        const std::string path = data_dir_ + "/scripts/" + sc + ".lrvn";
        if (!read_file_bytes(path, bytes) || bytes.size() < 16u)
            continue;
        if (std::memcmp(bytes.data(), "LRVN", 4) != 0 || rd32(bytes.data() + 4) != 1u)
            continue;
        const std::uint32_t op_count = rd32(bytes.data() + 8);
        std::size_t pos = 16u;
        std::vector<std::pair<std::size_t, std::uint32_t>> cg_ops;
        bool ok = true;
        for (std::uint32_t i = 0; i < op_count; ++i) {
            if (pos + 4u > bytes.size()) {
                ok = false;
                break;
            }
            const std::uint8_t op = bytes[pos];
            const std::uint8_t argc = bytes[pos + 1];
            pos += 4u;
            if (pos + argc * 4u > bytes.size()) {
                ok = false;
                break;
            }
            if (op == OP_CG && argc >= 1)
                cg_ops.emplace_back(i, rd32(bytes.data() + pos));
            pos += argc * 4u;
        }
        if (!ok || cg_ops.empty() || pos + 4u > bytes.size())
            continue;
        const std::uint32_t str_count = rd32(bytes.data() + pos);
        pos += 4u;
        std::vector<std::string> strs;
        strs.reserve(str_count);
        for (std::uint32_t i = 0; i < str_count; ++i) {
            if (pos + 2u > bytes.size()) {
                ok = false;
                break;
            }
            const std::uint16_t len = rd16(bytes.data() + pos);
            pos += 2u;
            if (pos + len > bytes.size()) {
                ok = false;
                break;
            }
            strs.emplace_back(reinterpret_cast<const char *>(bytes.data() + pos), len);
            pos += len;
        }
        if (!ok)
            continue;
        for (const auto &entry : cg_ops) {
            if (entry.second >= strs.size())
                continue;
            const std::string key = lower_str(strs[entry.second]);
            if (key.empty() || key == "black" || key == "white")
                continue;
            if (cg_index_.find(key) == cg_index_.end()) {
                cg_index_.emplace(key, std::make_pair(sc, entry.first));
            }
        }
    }
}

bool VnEngine::jump_to_cg(const std::string &cg_stem) {
    ensure_cg_index();
    const std::string wanted = lower_str(cg_stem);
    const auto it = cg_index_.find(wanted);
    if (it == cg_index_.end())
        return false;
    stop_audio();
    vram_released_ = false;
    clear_prev_bg();
    clear_char_textures();
    flash_active_ = false;
    blackout_ = false;
    tone_type_.clear();
    cam_from_x_ = cam_from_y_ = cam_to_x_ = cam_to_y_ = 0;
    cam_start_ = -1.f;
    if (!load_scenario(it->second.first, 0, false))
        return false;

    const std::size_t target_pc = it->second.second;
    pc_ = 0;
    while (pc_ < target_pc && pc_ < ops_.size()) {
        const Instruction &ins = ops_[pc_++];
        if (ins.opcode == OP_CG && !ins.args.empty()) {
            const std::string cg = str(ins.args[0]);
            if (is_event_cg_name(lower_str(cg)))
                clear_char_textures();
            set_bg(cg, false);
        } else if (ins.opcode == OP_CHAR && ins.args.size() >= 4) {
            set_char(str(ins.args[0]), std::atoi(str(ins.args[1]).c_str()),
                     std::atoi(str(ins.args[2]).c_str()), std::atoi(str(ins.args[3]).c_str()), false);
        } else if (ins.opcode == OP_CLEAR_CHAR) {
            clear_chars(ins.args.empty() ? "" : str(ins.args[0]));
        } else if (ins.opcode == OP_BGM && !ins.args.empty()) {
            play_bgm(str(ins.args[0]), 0);
        } else if (ins.opcode == OP_STOP_BGM) {
            stop_bgm(0);
        } else if (ins.opcode == OP_ENV_SE && !ins.args.empty()) {
            play_env_se(str(ins.args[0]));
        } else if (ins.opcode == OP_STOP_ENV_SE) {
            stop_env_se();
        } else if (ins.opcode == OP_TONE && !ins.args.empty()) {
            set_tone(str(ins.args[0]));
        } else if (ins.opcode == OP_ON_FLAG && !ins.args.empty()) {
            flags_.insert(std::atoi(str(ins.args[0]).c_str()));
        }
    }

    // Explicitly show the requested CG/BG (never blacked out or overwritten by later ops!).
    if (is_event_cg_name(wanted))
        clear_char_textures();
    set_bg(wanted, false);
    blackout_ = false;
    pc_ = std::min(target_pc + 1u, ops_.size());

    // Advance straight to the accompanying dialogue line while keeping this CG locked on screen.
    speaker_.clear();
    voice_.clear();
    line_.clear();
    waiting_ = false;
    while (pc_ < ops_.size()) {
        const Instruction &ins = ops_[pc_++];
        if (ins.opcode == OP_TEXT && ins.args.size() >= 3) {
            speaker_ = to_ascii_safe(str(ins.args[0]));
            voice_ = str(ins.args[1]);
            line_ = to_ascii_safe(str(ins.args[2]));
            mark_line_read(current_scenario_, pc_, line_);
            push_backlog(speaker_, voice_, line_, current_scenario_, pc_);
            capture_rollback();
            if (!voice_.empty())
                play_voice(voice_);
            line_start_elapsed_ = -1.f;
            line_done_elapsed_ = -1.f;
            line_fully_shown_ = (text_speed_cps(textbox_prefs_.text_speed) <= 0.f);
            waiting_ = true;
            break;
        } else if (ins.opcode == OP_CG || ins.opcode == OP_BLACKOUT || ins.opcode == OP_CHANGE) {
            // Stop before a different scene/blackout replaces the requested image!
            line_ = "(Scene preview — press Confirm to continue)";
            line_start_elapsed_ = -1.f;
            line_fully_shown_ = true;
            waiting_ = true;
            break;
        } else if (ins.opcode == OP_CHAR && ins.args.size() >= 4 && !is_event_cg_name(wanted)) {
            set_char(str(ins.args[0]), std::atoi(str(ins.args[1]).c_str()),
                     std::atoi(str(ins.args[2]).c_str()), std::atoi(str(ins.args[3]).c_str()), false);
        } else if (ins.opcode == OP_BGM && !ins.args.empty()) {
            play_bgm(str(ins.args[0]), 0);
        } else if (ins.opcode == OP_ENV_SE && !ins.args.empty()) {
            play_env_se(str(ins.args[0]));
        }
    }
    return true;
}

void VnEngine::render_choices(float elapsed) const {
    (void)elapsed;
    if (pending_choices_.empty())
        return;
    SoftText &st = soft_text();
    const int count = static_cast<int>(pending_choices_.size());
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
            const Rgba bg = sel ? Rgba{34, 66, 102, 242} : Rgba{12, 18, 30, 234};
            const Rgba outer = sel ? Rgba{168, 218, 255, 240} : Rgba{106, 178, 236, 200};
            const Rgba inner = sel ? Rgba{132, 200, 250, 128} : Rgba{76, 134, 188, 96};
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

    const int hint_y = std::min(kScreenH - 24, start_y + total_h + 10);
    ui_fill_round_rect(renderer_, kScreenW / 2 - 96, hint_y, 192, 19, 9, {10, 16, 28, 204});
    st.draw_center(kScreenW / 2, hint_y + 3, "Up / Down: Choose    Confirm: Pick", {248, 250, 255, 255}, 10,
                   FontKind::Body);
}

void VnEngine::render_backlog() const {
    SoftText &st = soft_text();
    const Rgba bg = light_theme_ ? Rgba{250, 252, 255, 238} : Rgba{10, 16, 28, 242};
    const Rgba outer = light_theme_ ? Rgba{94, 138, 214, 230} : Rgba{112, 196, 255, 218};
    const Rgba inner = light_theme_ ? Rgba{168, 196, 240, 145} : Rgba{76, 134, 188, 105};
    const Rgba title_c = light_theme_ ? Rgba{58, 98, 184, 255} : Rgba{168, 220, 255, 255};
    const Rgba txt_c = light_theme_ ? Rgba{42, 48, 68, 255} : Rgba{238, 246, 255, 255};
    const Rgba muted_c = light_theme_ ? Rgba{92, 108, 144, 255} : Rgba{178, 212, 242, 255};
    const Rgba line_c = light_theme_ ? Rgba{172, 198, 238, 180} : Rgba{76, 134, 188, 148};
    const Rgba sel_bg = light_theme_ ? Rgba{216, 230, 254, 220} : Rgba{32, 62, 98, 218};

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

    if (prefs.style == BoxStyleId::Original) {
        // You and Me and Her (Nitroplus) PC style: deep twilight-rose translucent box with rose/sky hairline.
        bw = 468;
        bh = (prefs.size == BoxSizeId::Compact) ? 58 : ((prefs.size == BoxSizeId::Large) ? 90 : 74);
        const int bx = (kScreenW - bw) / 2;
        const int by = kScreenH - bh - (prefs.show_quick_bar ? 15 : 4);
        const std::uint8_t bg_a =
            static_cast<std::uint8_t>(std::max(100, std::min(238, prefs.opacity_pct * 212 / 100)));
        ui_fill(r, bx, by, bw, bh, {18, 10, 20, bg_a});
        ui_stroke_round_rect(r, bx, by, bw, bh, 2, {255, 92, 138, 220});
        ui_fill(r, bx, by, bw, 2, {92, 200, 255, 225});

        const Rgba pc_fill{254, 242, 248, 255};
        const Rgba pc_out{12, 5, 14, 255};
        if (!speaker.empty()) {
            const int sp_sz = std::max(11, font_sz);
            const int sw = std::max(74, st.measure_width(speaker, sp_sz, FontKind::Title) + 20);
            ui_fill(r, bx, by - 19, sw, 18,
                    {28, 13, 28, static_cast<std::uint8_t>(std::min(242, bg_a + 14))});
            ui_stroke_round_rect(r, bx, by - 19, sw, 18, 0, {255, 92, 138, 220});
            ui_fill(r, bx, by - 19, 3, 18, {92, 200, 255, 250});
            st.draw_outlined(bx + 11, by - 16, speaker, pc_fill, pc_out, sp_sz, FontKind::Title);
        }

        const int pad_x = 14;
        const int pad_y = (prefs.size == BoxSizeId::Compact) ? 9 : 11;
        if (is_end_msg) {
            st.draw_outlined(bx + pad_x, by + pad_y + 2, "End of converted scenario.", pc_fill, pc_out,
                             font_sz, body_kind);
            st.draw_outlined(bx + pad_x, by + pad_y + line_h + 4,
                             "Press Confirm for next scene, or Back for menu.", {198, 226, 248, 255}, pc_out,
                             std::max(10, font_sz - 1), body_kind);
        } else {
            const auto lines = st.wrap_px(text, bw - pad_x * 2 - 14, font_sz, body_kind);
            std::size_t budget = visible_chars;
            for (int i = 0; i < static_cast<int>(lines.size()) && i < max_lines; ++i) {
                if (budget == 0)
                    break;
                const std::string &full_line = lines[static_cast<std::size_t>(i)];
                const int ly = by + pad_y + i * line_h;
                if (budget >= full_line.size()) {
                    budget -= full_line.size();
                    st.draw_outlined(bx + pad_x, ly, full_line, pc_fill, pc_out, font_sz, body_kind);
                } else {
                    const std::size_t snap = utf8_snap_len(full_line, budget);
                    const int clip_w = st.measure_width(full_line.substr(0, snap), font_sz, body_kind);
                    if (clip_w > 0) {
                        st.draw_outlined_clipped(bx + pad_x, ly, full_line, pc_fill, pc_out, clip_w, font_sz,
                                                 body_kind);
                    }
                    budget = 0;
                }
            }
        }
        if (show_advance_prompt) {
            const int ay = by + bh - 12 + static_cast<int>(std::sin(elapsed * 4.2f) * 1.5f);
            ui_fill(r, bx + bw - 18, ay, 9, 2, {158, 214, 255, 245});
            ui_fill(r, bx + bw - 15, ay + 3, 6, 2, {220, 240, 255, 235});
        }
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

    if (!speaker.empty()) {
        const int sp_sz = std::max(11, font_sz);
        const int sw = std::max(84, st.measure_width(speaker, sp_sz, FontKind::Title) + 32);
        ui_fill_round_rect(r, bx + 10, by - 20, sw, 22, 10, pal.speaker_bg);
        ui_stroke_round_rect(r, bx + 10, by - 20, sw, 22, 10, pal.outer);
        ui_draw_diamond(r, bx + 22, by - 9, 3, pal.ribbon);
        st.draw(bx + 30, by - 16, speaker, prefs.color_text ? line_color : pal.speaker_text, sp_sz,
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

    // Smooth camera pan offset
    int cam_dx = cam_to_x_, cam_dy = cam_to_y_;
    if (cam_start_ >= 0.f) {
        const float ct = (elapsed - cam_start_) / std::max(0.05f, cam_dur_);
        if (ct >= 1.0f)
            cam_start_ = -1.f;
        else {
            const float ease = std::max(0.f, ct);
            cam_dx = cam_from_x_ + static_cast<int>((cam_to_x_ - cam_from_x_) * ease);
            cam_dy = cam_from_y_ + static_cast<int>((cam_to_y_ - cam_from_y_) * ease);
        }
    }
    const int bg_margin = (cam_dx != 0 || cam_dy != 0) ? 16 : 0;

    auto draw_bg_layer = [&](SDL_Texture *tex, bool is_solid, SDL_Color solid, std::uint8_t alpha) {
        SDL_Rect full{-bg_margin + cam_dx, -bg_margin + cam_dy, kScreenW + bg_margin * 2,
                      kScreenH + bg_margin * 2};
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

    if (!blackout_) {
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
            cx += cam_dx / 2;
            const int dst_y = kScreenH - slot.h + slot.bottom_pad + slot.y * kScreenH / 600 + cam_dy / 2;
            SDL_Rect dst{cx - slot.w / 2, dst_y, slot.w, slot.h};
            SDL_RenderCopy(renderer_, slot.texture, nullptr, &dst);
            ++visible_idx;
            ++i;
        }
    }

    // Subtle @Tone atmosphere veil
    if (tone_type_ == "monochrome") {
        fill(renderer_, 0, 0, kScreenW, kScreenH, 40, 44, 52, 86);
    } else if (tone_type_ == "negative" || tone_type_ == "mono_negative") {
        fill(renderer_, 0, 0, kScreenW, kScreenH, 22, 18, 56, 108);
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
        if (is_voice_playing()) {
            // Keep resetting the post-voice pause clock until the voice line finishes speaking.
            line_done_elapsed_ = elapsed;
        } else if (elapsed - line_done_elapsed_ >= auto_delay) {
            waiting_ = false;
            run_until_pause();
            if (++lines_since_autosave_ >= 10) {
                lines_since_autosave_ = 0;
                save_progress();
            }
        }
    }

    const UiTheme &theme = (active_theme_ != nullptr)
                               ? *active_theme_
                               : get_theme(light_theme_ ? ThemeId::SoraSky8Bit : ThemeId::NightRabbit);
    draw_styled_textbox(renderer_, theme, textbox_prefs_, speaker_, line_, elapsed,
                        waiting_ && line_fully_shown_, ended_, vis_chars);
    render_quick_bar(theme);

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

void VnEngine::save_global_data() const {
    std::ofstream out(data_dir_ + "/global.dat", std::ios::trunc);
    if (!out)
        return;
    out << "PLAY " << play_seconds_ << '\n';
    for (int id : global_flags_)
        out << "G " << id << '\n';
    for (const std::string &cg : seen_cgs_)
        out << "CG " << cg << '\n';
    for (const std::string &sc : visited_scenarios_)
        out << "SC " << sc << '\n';
}

void VnEngine::load_global_data() {
    global_flags_.clear();
    seen_cgs_.clear();
    visited_scenarios_.clear();
    std::ifstream in(data_dir_ + "/global.dat");
    if (!in)
        return;
    std::string tag, val;
    while (in >> tag >> val) {
        if (tag == "PLAY")
            play_seconds_ = static_cast<std::uint64_t>(std::strtoull(val.c_str(), nullptr, 10));
        else if (tag == "G")
            global_flags_.insert(std::atoi(val.c_str()));
        else if (tag == "CG")
            seen_cgs_.insert(lower_str(val));
        else if (tag == "SC")
            visited_scenarios_.insert(lower_str(val));
    }
}

void VnEngine::save_read_hashes() const {
    std::ofstream out(data_dir_ + "/read.dat", std::ios::trunc);
    if (!out)
        return;
    for (std::uint64_t h : read_hashes_)
        out << h << '\n';
}

void VnEngine::load_read_hashes() {
    read_hashes_.clear();
    std::ifstream in(data_dir_ + "/read.dat");
    std::uint64_t h = 0;
    while (in >> h)
        read_hashes_.insert(h);
}

bool VnEngine::write_state_file(const std::string &path) const {
    std::ofstream out(path, std::ios::trunc);
    if (!out)
        return false;
    out << current_scenario_ << '\n' << pc_ << '\n';
    out << "T " << now_timestamp() << '\n';
    if (!speaker_.empty())
        out << "N " << sanitize_single_line(speaker_, 32) << '\n';
    if (!line_.empty())
        out << "L " << sanitize_single_line(line_, 64) << '\n';
    if (!bg_name_.empty())
        out << "B " << bg_name_ << '\n';
    out << "S " << play_seconds_ << '\n';
    for (int id : flags_)
        out << "F " << id << '\n';
    return static_cast<bool>(out);
}

bool VnEngine::load_state_file(const std::string &path) {
    SaveState saved;
    if (!read_save_file(path, saved))
        return false;
    if (!load_scenario(saved.scenario, 0, false))
        return false;
    // Replay visual/audio state up to saved.pc without letting unchosen branch flags corrupt saved.flags.
    const std::size_t target_pc = std::min(saved.pc, ops_.size());
    const bool saved_on_text = (target_pc > 0 && ops_[target_pc - 1].opcode == OP_TEXT);
    const bool saved_on_select = (target_pc > 0 && ops_[target_pc - 1].opcode == OP_START_SELECT);
    const std::size_t replay_end = (saved_on_text || saved_on_select) ? (target_pc - 1) : target_pc;
    while (pc_ < replay_end) {
        const Instruction &ins = ops_[pc_++];
        if (ins.opcode == OP_CG && !ins.args.empty()) {
            const std::string cg = str(ins.args[0]);
            if (is_event_cg_name(lower_str(cg)))
                clear_char_textures();
            set_bg(cg, false);
        } else if (ins.opcode == OP_CHAR && ins.args.size() >= 4)
            set_char(str(ins.args[0]), std::atoi(str(ins.args[1]).c_str()),
                     std::atoi(str(ins.args[2]).c_str()), std::atoi(str(ins.args[3]).c_str()), false);
        else if (ins.opcode == OP_CLEAR_CHAR)
            clear_chars(ins.args.empty() ? "" : str(ins.args[0]));
        else if (ins.opcode == OP_BGM && !ins.args.empty())
            play_bgm(str(ins.args[0]), 0);
        else if (ins.opcode == OP_STOP_BGM)
            stop_bgm(0);
        else if (ins.opcode == OP_ENV_SE && !ins.args.empty())
            play_env_se(str(ins.args[0]));
        else if (ins.opcode == OP_STOP_ENV_SE)
            stop_env_se();
        else if (ins.opcode == OP_TONE && !ins.args.empty())
            set_tone(str(ins.args[0]));
        else if (ins.opcode == OP_BLACKOUT)
            blackout_ = true;
        else if (ins.opcode == OP_ADD_SELECT && !ins.args.empty()) {
            const std::string txt = to_ascii_safe(str(ins.args[0]));
            const std::string hint = ins.args.size() >= 2 ? to_ascii_safe(str(ins.args[1])) : std::string();
            pending_choices_.push_back(ChoiceItem{txt, hint});
        } else if (ins.opcode == OP_START_SELECT) {
            pending_choices_.clear();
        }
    }
    flags_.clear();
    for (int fid : saved.flags)
        flags_.insert(fid);
    if (saved_on_select && !pending_choices_.empty()) {
        pc_ = target_pc;
        choosing_ = true;
        choice_sel_ = 0;
        waiting_ = false;
        return true;
    }
    pending_choices_.clear();
    if (saved_on_text && ops_[target_pc - 1].args.size() >= 3) {
        const Instruction &txt = ops_[target_pc - 1];
        pc_ = target_pc;
        speaker_ = to_ascii_safe(str(txt.args[0]));
        voice_ = str(txt.args[1]);
        line_ = to_ascii_safe(str(txt.args[2]));
        waiting_ = true;
        line_fully_shown_ = true;
        return true;
    }
    pc_ = target_pc;
    waiting_ = false;
    run_until_pause();
    return true;
}

void VnEngine::save_progress() const {
    if (current_scenario_.empty())
        return;
    write_state_file(data_dir_ + "/save.dat");
}

bool VnEngine::load_progress(SaveState &out) const {
    return read_save_file(data_dir_ + "/save.dat", out);
}

bool VnEngine::quick_save() {
    if (current_scenario_.empty())
        return false;
    const bool ok = write_state_file(data_dir_ + "/quicksave.dat");
    show_toast(ok ? "Quick Saved!" : "Quick Save failed");
    return ok;
}

bool VnEngine::quick_load() {
    stop_audio();
    const bool ok = load_state_file(data_dir_ + "/quicksave.dat");
    show_toast(ok ? "Quick Loaded!" : "No Quick Save yet");
    return ok;
}

bool VnEngine::save_slot(int slot) const {
    if (slot < 1 || slot > kSaveSlotCount || current_scenario_.empty())
        return false;
    save_global_data();
    save_read_hashes();
    return write_state_file(slot_path(data_dir_, slot));
}

bool VnEngine::read_slot_meta(int slot, SaveState &out) const {
    if (slot < 1 || slot > kSaveSlotCount)
        return false;
    return read_save_file(slot_path(data_dir_, slot), out);
}

bool VnEngine::delete_slot(int slot) const {
    if (slot < 1 || slot > kSaveSlotCount)
        return false;
    return std::remove(slot_path(data_dir_, slot).c_str()) == 0;
}

bool VnEngine::has_any_slot() const {
    SaveState tmp;
    for (int i = 1; i <= kSaveSlotCount; ++i) {
        if (read_slot_meta(i, tmp))
            return true;
    }
    return false;
}

bool VnEngine::load_slot(int slot) {
    if (slot < 1 || slot > kSaveSlotCount)
        return false;
    return load_state_file(slot_path(data_dir_, slot));
}

} // namespace lr
