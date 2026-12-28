#include "vn_audio_internal.hpp"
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
        vn_audio_install_postmix();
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
        vn_audio_clear_postmix();
        Mix_CloseAudio();
    }
    IMG_Quit();
}

void VnEngine::set_textbox_prefs(const TextBoxPrefs &prefs) {
    textbox_prefs_ = prefs;
    apply_volumes();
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


} // namespace lr
