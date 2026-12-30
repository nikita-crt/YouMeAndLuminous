#pragma once
// Modern LRVN visual novel runtime for Luminous Rabbit (PSP 480x272 & host).
// Features:
//   - Smooth BG/CG crossfades, sprite fade-ins, @Move/@Leave, @MoveCamera, @Flash, @Tone
//   - Independent volume mixer (Master / BGM / SFX / Voice)
//   - Optional voice.pak playback (LRPK v1 Ogg Vorbis) + ambient @PlayEnvSe loop
//   - Real @if/@elsif/@else branching + @AddSelect/@StartSelect choice menu
//   - 36 manual save slots + auto-save + Quick Save / Quick Load (with thumbnails & playtime)
//   - Skip mode (fast-forward / skip read-only), Auto Mode, Rollback (30 steps)
//   - Interactive Backlog (jump back to snapshot / replay voice)
//   - Persistent read-line %, seen CGs, visited scenarios, and total playtime

#include "meta_state.hpp"
#include "pak_archive.hpp"
#include "theme.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_mixer.h>

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

namespace lr {

struct Instruction {
    std::uint8_t opcode{};
    std::vector<std::uint32_t> args;
};

struct CharSlot {
    std::string file;
    SDL_Texture *texture{};
    int x{}; // center X in 800x600 space
    int y{}; // offset Y in 800x600 space
    int w{};
    int h{};
    int bottom_pad{}; // Transparent rows below lowest visible pixel (keeps flat cut flush to bottom)
    int order{};
    float fade_start{-1.f};
    // Move / Leave animation
    int move_from_x{};
    int move_from_y{};
    int move_to_x{};
    int move_to_y{};
    float move_start{-1.f};
    float move_dur{0.5f};
    bool leaving{};
};

struct ChoiceItem {
    std::string text;
    std::string hint;
};

struct SnapshotChar {
    std::string file;
    int x{};
    int y{};
    int order{};
};

struct RollbackSnapshot {
    std::string scenario;
    std::size_t pc{};
    std::string speaker;
    std::string voice;
    std::string line;
    std::string bg_name;
    bool blackout{};
    std::string bgm_name;
    std::string env_se_name;
    std::string tone_type;
    bool crt_active{};
    bool retro_box_active{};
    bool glitch_active{};
    SDL_Color veil_color{0, 0, 0, 255};
    std::uint8_t veil_alpha{0};
    std::set<int> flags;
    std::vector<SnapshotChar> chars;
};

struct BacklogEntry {
    std::string speaker;
    std::string voice;
    std::string line;
    std::string scenario;
    std::size_t pc{};
};

struct SaveState {
    std::string scenario;
    std::size_t pc{};
    std::string timestamp;
    std::string speaker;
    std::string snippet;
    std::string bg_name;
    std::uint64_t play_seconds{};
    std::vector<int> flags;
    int last_select{};
};

constexpr int kSaveSlotCount = 36;
constexpr std::size_t kTotalScriptLines = 16655;

class VnEngine {
  public:
    VnEngine(SDL_Renderer *renderer, const std::string &data_dir);
    ~VnEngine();

    [[nodiscard]] bool has_data() const {
        return !scenarios_.empty();
    }
    [[nodiscard]] const std::string &data_dir() const {
        return data_dir_;
    }
    [[nodiscard]] std::size_t scenario_count() const {
        return scenarios_.size();
    }
    [[nodiscard]] const std::vector<std::string> &scenarios() const {
        return scenarios_;
    }
    [[nodiscard]] const std::string &current_scenario() const {
        return current_scenario_;
    }
    [[nodiscard]] const std::string &current_bg_name() const {
        return bg_name_;
    }
    [[nodiscard]] bool audio_ready() const {
        return audio_ready_;
    }

    [[nodiscard]] bool choosing() const {
        return choosing_;
    }
    [[nodiscard]] bool phone_open() const {
        return phone_open_;
    }
    [[nodiscard]] bool backlog_open() const {
        return backlog_open_;
    }
    [[nodiscard]] std::size_t backlog_size() const {
        return backlog_.size();
    }
    [[nodiscard]] bool auto_mode() const {
        return auto_mode_;
    }
    [[nodiscard]] bool skip_mode() const {
        return skip_mode_;
    }
    [[nodiscard]] bool light_theme() const {
        return light_theme_;
    }

    [[nodiscard]] std::uint64_t play_seconds() const {
        return play_seconds_;
    }
    [[nodiscard]] std::size_t read_count() const {
        return read_hashes_.size();
    }
    [[nodiscard]] float read_percent() const {
        return std::min(100.f, static_cast<float>(read_hashes_.size()) * 100.f /
                                   static_cast<float>(kTotalScriptLines));
    }
    [[nodiscard]] std::size_t seen_cg_count() const {
        return seen_cgs_.size();
    }
    [[nodiscard]] bool is_cg_seen(const std::string &stem) const;
    [[nodiscard]] std::size_t visited_scenario_count() const {
        return visited_scenarios_.size();
    }
    [[nodiscard]] bool is_scenario_visited(const std::string &stem) const;

    void set_light_theme(bool light) {
        light_theme_ = light;
    }
    void set_textbox_prefs(const TextBoxPrefs &prefs);
    void set_controls_prefs(const ControlsPrefs &prefs) {
        ctrl_prefs_ = prefs;
    }
    [[nodiscard]] const std::string &current_voice() const {
        return voice_;
    }
    [[nodiscard]] std::size_t current_pc() const {
        return pc_;
    }
    void set_theme(const UiTheme *theme) {
        active_theme_ = theme;
        if (theme != nullptr)
            light_theme_ = theme->light_ui;
    }
    void apply_volumes();

    bool start(bool resume = true);
    bool load_scenario(const std::string &stem, std::size_t start_pc = 0, bool auto_run = true);
    bool play_file_bgm(const std::string &full_path, const std::string &label);
    bool play_file_se(const std::string &full_path, const std::string &label);
    void stop_audio();
    void on_psp_resume();
    [[nodiscard]] bool is_audio_playing() const;
    [[nodiscard]] bool is_voice_playing() const;
    [[nodiscard]] const std::string &playing_label() const {
        return playing_label_;
    }
    [[nodiscard]] bool has_save_file() const;

    void advance();
    void rollback();
    void move_choice(int delta);
    void open_phone(const std::string &mode);
    void phone_move(int dx, int dy);
    void phone_press();
    void phone_back();
    void toggle_backlog();
    void scroll_backlog(int delta);
    void backlog_confirm(); // jump back or replay voice of selected line
    void replay_voice();
    void toggle_auto_mode() {
        auto_mode_ = !auto_mode_;
        if (auto_mode_) {
            skip_mode_ = false;
            show_toast("Auto Mode: On", 1.2f);
        } else {
            show_toast("Auto Mode: Off", 1.2f);
        }
    }
    void toggle_skip_mode() {
        skip_mode_ = !skip_mode_;
        if (skip_mode_) {
            auto_mode_ = false;
            show_toast("Skip Mode: On", 1.2f);
        } else {
            show_toast("Skip Mode: Off", 1.2f);
        }
    }
    void toggle_ui() {
        ui_hidden_ = !ui_hidden_;
    }
    void step_scenario(int delta);
    bool jump_to_cg(const std::string &cg_stem);
    void show_toast(const std::string &msg, float duration = 1.6f);
    void release_vram();
    void restore_vram();
    void tick_playtime(float elapsed);
    void render(float elapsed, bool paused = false);

    void save_progress() const;
    [[nodiscard]] bool load_progress(SaveState &out) const;
    bool quick_save();
    bool quick_load();

    bool save_slot(int slot) const;
    bool load_slot(int slot);
    [[nodiscard]] bool read_slot_meta(int slot, SaveState &out) const;
    bool delete_slot(int slot) const;
    [[nodiscard]] bool has_any_slot() const;

    MetaState &meta_state() {
        return meta_;
    }
    const MetaState &meta_state() const {
        return meta_;
    }
    void play_meta_voice(const std::string &name) {
        play_voice(name);
    }

  private:
    const std::string &str(std::uint32_t id) const;
    std::string resolve_scenario_name(const std::string &name) const;
    bool eval_condition(const std::string &expr) const;
    void push_backlog(const std::string &speaker, const std::string &voice, const std::string &line,
                      const std::string &scenario, std::size_t pc);
    void capture_rollback();
    bool restore_snapshot(const RollbackSnapshot &snap);
    std::uint64_t hash_line(const std::string &scenario, std::size_t pc, const std::string &line) const;
    void mark_line_read(const std::string &scenario, std::size_t pc, const std::string &line);

    void run_until_pause();
    void set_bg(const std::string &name, bool allow_fade = true);
    void set_char(const std::string &name, int x, int y, int order, bool allow_fade = true);
    void clear_chars(const std::string &id);
    void move_char(const std::string &id, int mx, int my, int time_ms, bool leaving);
    void set_camera(int x, int y, int time_ms);
    void set_tone(const std::string &tone_type);
    void trigger_flash(const std::string &color_str, int duration_ms);
    void play_bgm(const std::string &name, int fade_ms);
    void stop_bgm(int fade_ms);
    void play_se(const std::string &name);
    void play_env_se(const std::string &name);
    void stop_env_se();
    void play_voice(const std::string &name);
    void stop_voice();
    void ensure_cg_index();
    void clear_char_textures();
    void clear_prev_bg();
    void clear_fx_textures();
    void ensure_loading_texture();
    void release_loading_texture();
    void ensure_crt_texture();
    void clear_render_fx_textures();
    void load_bg_into_slot(SDL_Texture *&tex, int &tw, int &th, const std::string &key);

    void save_global_data() const;
    void load_global_data();
    void save_read_hashes() const;
    void load_read_hashes();
    bool write_state_file(const std::string &path) const;
    bool load_state_file(const std::string &path);

    void render_choices(float elapsed) const;
    void render_phone(float elapsed) const;
    void render_backlog() const;
    void render_quick_bar(const UiTheme &theme) const;

    SDL_Renderer *renderer_{};
    std::string data_dir_;
    MetaState meta_;
    std::vector<std::string> scenarios_;
    std::string current_scenario_;
    std::vector<Instruction> ops_;
    std::vector<std::string> strings_;
    std::size_t pc_{};

    std::string speaker_;
    std::string voice_;
    std::string line_;
    bool cur_line_was_read_{};
    bool waiting_{};
    bool blackout_{};
    bool ui_hidden_{};
    bool ended_{};
    bool light_theme_{};
    TextBoxPrefs textbox_prefs_{};
    ControlsPrefs ctrl_prefs_{};
    const UiTheme *active_theme_{};

    // Choice & branching state
    std::vector<ChoiceItem> pending_choices_;
    bool choosing_{};
    int choice_sel_{};
    int last_select_{};
    bool phone_open_{};
    std::string phone_mode_{"aoi"};
    std::string phone_digits_;
    int phone_sel_{};
    std::set<int> flags_;
    std::set<int> global_flags_;

    // Read tracking, gallery unlocks, playtime
    std::unordered_set<std::uint64_t> read_hashes_;
    std::set<std::string> seen_cgs_;
    std::set<std::string> visited_scenarios_;
    std::uint64_t play_seconds_{};
    float last_playtime_tick_{-1.f};
    bool dirty_global_{};

    // Rollback & Backlog state
    std::vector<RollbackSnapshot> rollback_stack_;
    std::vector<BacklogEntry> backlog_;
    bool backlog_open_{};
    int backlog_sel_{};

    // Current & transitioning background + camera + tone (single reusable streaming textures)
    SDL_Texture *bg_texture_{};
    int bg_tex_w_{};
    int bg_tex_h_{};
    SDL_Color bg_solid_{0, 0, 0, 255};
    bool bg_is_solid_{true};
    std::string bg_name_;

    SDL_Texture *prev_bg_texture_{};
    int prev_bg_tex_w_{};
    int prev_bg_tex_h_{};
    SDL_Color prev_bg_solid_{0, 0, 0, 255};
    bool prev_bg_is_solid_{true};
    float bg_fade_start_{-1.f};
    float bg_fade_dur_{0.38f};
    bool bg_fade_active_{};
    bool vram_released_{};

    int cam_from_x_{}, cam_from_y_{}, cam_to_x_{}, cam_to_y_{};
    float cam_start_{-1.f}, cam_dur_{0.6f};
    float cam_zoom_from_{1.f}, cam_zoom_to_{1.f};
    float cam_zoom_start_{-1.f}, cam_zoom_dur_{0.8f};
    float shake_start_{-1.f}, shake_dur_{0.35f};
    int shake_amp_{0};
    std::string tone_type_;
    bool crt_active_{};
    bool retro_box_active_{};
    bool glitch_active_{};

    // Persistent screen veil (CreateColorSP/EX + Fade + FadeDelete blackout/whiteout lifecycle)
    SDL_Color veil_color_{0, 0, 0, 255};
    float veil_from_a_{0.f};
    float veil_to_a_{0.f};
    float veil_cur_a_{0.f};
    float veil_start_{-1.f};
    float veil_dur_{0.4f};
    bool veil_animating_{};

    // WorldReCreateAccess negative shock pulse
    float nega_flash_start_{-1.f};
    float nega_flash_dur_{0.55f};
    bool nega_flash_active_{};

    // Lazily cached PC FX textures extracted by build_totono_data.py (data/bg/fx_loading.png & fx_crt.png)
    SDL_Texture *fx_loading_tex_{};
    SDL_Texture *fx_crt_tex_{};
    bool fx_loading_tried_{};
    bool fx_crt_tried_{};

    // Flash & Totono loading/glitch/CRT transition effects
    SDL_Color flash_color_{255, 255, 255, 255};
    float flash_start_{-1.f};
    float flash_dur_{0.35f};
    bool flash_active_{};
    float loading_start_{-1.f};
    float loading_dur_{1.35f};
    bool loading_active_{};
    bool trans_active_{};
    std::string trans_kind_;
    float trans_start_{-1.f};
    float trans_dur_{0.45f};

    // Playback timers & HUD toast
    float last_elapsed_{};
    float line_start_elapsed_{-1.f};
    float line_done_elapsed_{-1.f};
    float last_skip_step_{-1.f};
    bool line_fully_shown_{true};
    float last_voice_dur_sec_{0.f};
    int lines_since_autosave_{0};
    bool auto_mode_{};
    bool skip_mode_{};
    std::string toast_msg_;
    float toast_until_{0.f};

    std::vector<CharSlot> chars_;

    // CG -> (scenario, pc) lazy index for Museum "Jump to Scene"
    bool cg_index_built_{};
    std::map<std::string, std::pair<std::string, std::size_t>> cg_index_;

    // Audio mixer (BGM music, ch0=SFX, ch2=EnvSE ambient loop, streamed Vorbis Voice)
    bool audio_ready_{};
    PakArchive voice_pak_;
    Mix_Music *bgm_{};
    std::string bgm_name_;
    Mix_Chunk *se_{};
    Mix_Chunk *env_se_chunk_{};
    std::string env_se_name_;
    std::string playing_label_;
};

// Shared styled VN dialogue box helper (used by both gameplay and Settings live preview).
void draw_styled_textbox(SDL_Renderer *r, const UiTheme &theme, const TextBoxPrefs &prefs,
                         const std::string &speaker, const std::string &text, float elapsed,
                         bool show_advance_prompt = true, bool is_end_msg = false,
                         std::size_t visible_chars = static_cast<std::size_t>(-1));

std::string format_playtime(std::uint64_t seconds);
std::string to_ascii_safe(const std::string &utf8);
std::vector<std::string> wrap_text(const std::string &text, std::size_t max_cols);

} // namespace lr
