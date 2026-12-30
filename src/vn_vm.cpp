#include "vn_engine.hpp"

#include "soft_ui.hpp"

#include <SDL2/SDL_mixer.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace lr {
namespace {

constexpr int kChSfx = 0;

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
    OP_LEAVE = 26,
    OP_CAMERA = 27,
    OP_TONE = 28,
    OP_PHONE = 29,
    OP_META_SET = 30,
    OP_META_CLEAR = 31,
    OP_SHAKE = 32,
    OP_ZOOM = 33,
    OP_FX = 34,
    OP_TRANSITION = 35,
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

bool is_event_cg_name(const std::string &lower_name) {
    if (lower_name.size() >= 2 && lower_name[0] == 'e' &&
        std::isalpha(static_cast<unsigned char>(lower_name[1]))) {
        return true;
    }
    return lower_name.rfind("sp", 0) == 0 || lower_name.rfind("cg", 0) == 0;
}

} // namespace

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
    crt_active_ = false;
    retro_box_active_ = false;
    glitch_active_ = false;
    veil_from_a_ = veil_to_a_ = veil_cur_a_ = 0.f;
    veil_start_ = -1.f;
    veil_animating_ = false;
    nega_flash_active_ = false;
    if (start_pc == 0) {
        clear_char_textures();
        clear_prev_bg();
        flash_active_ = false;
        loading_active_ = false;
        trans_active_ = false;
        cam_from_x_ = cam_from_y_ = cam_to_x_ = cam_to_y_ = 0;
        cam_start_ = -1.f;
        cam_zoom_from_ = cam_zoom_to_ = 1.f;
        cam_zoom_start_ = -1.f;
        shake_start_ = -1.f;
        shake_amp_ = 0;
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
    while (pc_ < ops_.size() && !waiting_ && !choosing_ && !phone_open_) {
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
            if (ins.args.size() >= 4 && !bg_is_solid_ && !is_event_cg_name(bg_name_))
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
        case OP_PHONE:
            open_phone(ins.args.empty() ? "aoi" : str(ins.args[0]));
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
        case OP_SHAKE:
            if (textbox_prefs_.screen_effects) {
                const int amp = ins.args.empty() ? 5 : std::atoi(str(ins.args[0]).c_str());
                const int ms = ins.args.size() >= 2 ? std::atoi(str(ins.args[1]).c_str()) : 380;
                if (amp <= 0 || ms <= 0) {
                    shake_amp_ = 0;
                    shake_start_ = -1.f;
                } else {
                    shake_amp_ = std::max(1, std::min(amp, 16));
                    shake_start_ = -1.f;
                    shake_dur_ = std::max(0.08f, static_cast<float>(ms) / 1000.f);
                }
            }
            break;
        case OP_ZOOM:
            if (textbox_prefs_.screen_effects && ins.args.size() >= 2) {
                const int raw_z0 = std::atoi(str(ins.args[0]).c_str());
                const float z0 = (raw_z0 <= 0) ? cam_zoom_to_ : (std::max(50, raw_z0) / 100.f);
                const float z1 = std::max(50, std::atoi(str(ins.args[1]).c_str())) / 100.f;
                const int ms = ins.args.size() >= 3 ? std::atoi(str(ins.args[2]).c_str()) : 750;
                if (ms <= 0) {
                    cam_zoom_from_ = cam_zoom_to_ = z1;
                    cam_zoom_start_ = -1.f;
                } else {
                    cam_zoom_from_ = z0;
                    cam_zoom_to_ = z1;
                    cam_zoom_start_ = 0.f; // Starts smoothly on next rendered frame
                    cam_zoom_dur_ = std::max(0.08f, static_cast<float>(ms) / 1000.f *
                                                        effects_speed_mul(textbox_prefs_.effects_speed));
                }
            }
            break;
        case OP_FX:
            if (textbox_prefs_.screen_effects && !ins.args.empty()) {
                const std::string fx = str(ins.args[0]);
                const int ms = ins.args.size() >= 2 ? std::atoi(str(ins.args[1]).c_str()) : 0;
                if (fx == "meta_loading") {
                    loading_active_ = true;
                    loading_start_ = -1.f;
                    // Exact PC GameFilterIn (500+500ms) + Wait(1000ms) = 2000ms from sq_compile.py.
                    const float base_s = static_cast<float>(ms > 0 ? ms : 2000) / 1000.f;
                    loading_dur_ = std::max(0.50f, base_s) * effects_speed_mul(textbox_prefs_.effects_speed);
                } else if (fx == "crt_on") {
                    crt_active_ = true;
                } else if (fx == "crt_off") {
                    crt_active_ = false;
                } else if (fx == "retro_on") {
                    retro_box_active_ = true;
                } else if (fx == "retro_off") {
                    retro_box_active_ = false;
                } else if (fx == "glitch_on") {
                    glitch_active_ = true;
                } else if (fx == "glitch_off") {
                    glitch_active_ = false;
                } else if (fx == "nega_flash") {
                    nega_flash_active_ = true;
                    nega_flash_start_ = -1.f;
                    nega_flash_dur_ = std::max(0.45f, static_cast<float>(ms > 0 ? ms : 650) / 1000.f) *
                                      effects_speed_mul(textbox_prefs_.effects_speed);
                } else if (fx == "veil_black" || fx == "veil_white" || fx == "veil_red") {
                    if (fx == "veil_white")
                        veil_color_ = {255, 255, 255, 255};
                    else if (fx == "veil_red")
                        veil_color_ = {168, 16, 22, 255};
                    else
                        veil_color_ = {0, 0, 0, 255};
                    if (ms <= 0) {
                        veil_from_a_ = veil_to_a_ = veil_cur_a_ = 255.f;
                        veil_start_ = -1.f;
                        veil_animating_ = false;
                    } else {
                        veil_from_a_ = veil_cur_a_;
                        veil_to_a_ = 255.f;
                        veil_start_ = -1.f;
                        veil_dur_ = std::max(0.10f, static_cast<float>(ms) / 1000.f) *
                                    effects_speed_mul(textbox_prefs_.effects_speed);
                        veil_animating_ = true;
                    }
                } else if (fx == "veil_clear") {
                    // If veil_black/white was queued in the same beat before a frame rendered,
                    // start clearing from its target alpha (255) so the fade-in actually plays!
                    const float start_a = (veil_to_a_ > veil_cur_a_) ? veil_to_a_ : veil_cur_a_;
                    if (ms <= 0 || start_a <= 1.f) {
                        veil_from_a_ = veil_to_a_ = veil_cur_a_ = 0.f;
                        veil_start_ = -1.f;
                        veil_animating_ = false;
                    } else {
                        veil_from_a_ = start_a;
                        veil_cur_a_ = start_a;
                        veil_to_a_ = 0.f;
                        veil_start_ = -1.f;
                        veil_dur_ = std::max(0.10f, static_cast<float>(ms) / 1000.f) *
                                    effects_speed_mul(textbox_prefs_.effects_speed);
                        veil_animating_ = true;
                    }
                }
            }
            break;
        case OP_TRANSITION:
            if (textbox_prefs_.screen_effects) {
                trans_kind_ = ins.args.empty() ? "noise" : str(ins.args[0]);
                const int ms = ins.args.size() >= 2 ? std::atoi(str(ins.args[1]).c_str()) : 1000;
                trans_active_ = true;
                // Keep -1.f so if loading_active_ is also queued on this beat, transition chains AFTER it!
                trans_start_ = -1.f;
                // Use exact PC duration from script/helper bytecode (1000ms mosaic/eyelid).
                trans_dur_ = std::max(0.18f, static_cast<float>(ms) / 1000.f) *
                             effects_speed_mul(textbox_prefs_.effects_speed);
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

void VnEngine::open_phone(const std::string &mode) {
    phone_mode_ = (mode == "miyuki") ? "miyuki" : "aoi";
    phone_digits_.clear();
    phone_sel_ = 0;
    phone_open_ = true;
    skip_mode_ = false;
    auto_mode_ = false;
}

void VnEngine::phone_move(int dx, int dy) {
    if (!phone_open_)
        return;
    int col = phone_sel_ % 3;
    int row = phone_sel_ / 3;
    col = (col + dx + 3) % 3;
    row = (row + dy + 5) % 5;
    phone_sel_ = row * 3 + col;
}

void VnEngine::phone_press() {
    if (!phone_open_)
        return;
    static const char *kKeys[15] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "0", "#", "DEL", "CALL", "BACK"};
    if (phone_sel_ < 12) {
        if (phone_digits_.size() < 11u)
            phone_digits_ += kKeys[phone_sel_];
    } else if (phone_sel_ == 12) {
        if (!phone_digits_.empty())
            phone_digits_.pop_back();
    } else if (phone_sel_ == 13) {
        const std::string dialed = phone_digits_;
        const std::string cur_sc = lower_str(current_scenario_);
        if (cur_sc == "a0113t") {
            if (dialed == "99905140514") {
                phone_open_ = false;
                show_toast("Connected!", 1.4f);
                load_scenario("a0113v", 0);
                save_progress();
                return;
            }
            if (dialed == "99905230523") {
                phone_open_ = false;
                show_toast("Connected!", 1.4f);
                load_scenario("a0113w", 0);
                save_progress();
                return;
            }
            if (dialed == "99956116886") {
                phone_open_ = false;
                show_toast("Connected!", 1.4f);
                load_scenario("a0113x", 0);
                save_progress();
                return;
            }
            if (!dialed.empty()) {
                phone_digits_.clear();
                show_toast("No answer...", 1.4f);
                return;
            }
        } else if (cur_sc == "e3424a") {
            if (dialed == "05140514") {
                phone_open_ = false;
                show_toast("Connected!", 1.4f);
                load_scenario("e3424h", 0);
                save_progress();
                return;
            }
            if (dialed.rfind("999", 0) == 0) {
                phone_open_ = false;
                show_toast("Calling " + dialed + "...", 1.6f);
                load_scenario("e3425", 0);
                save_progress();
                return;
            }
        }
        phone_open_ = false;
        show_toast(dialed.empty() ? "Hung up." : ("Calling " + dialed + "..."), 1.6f);
        run_until_pause();
        save_progress();
    } else {
        phone_open_ = false;
        run_until_pause();
    }
}

void VnEngine::phone_back() {
    if (!phone_open_)
        return;
    if (!phone_digits_.empty()) {
        phone_digits_.pop_back();
    } else {
        phone_open_ = false;
        run_until_pause();
    }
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
    if (loading_active_ || trans_active_ || bg_fade_active_) {
        // Clicking X during a loading card, wipe, or BG fade finishes it immediately instead of skipping unread dialogue.
        if (loading_active_) {
            loading_active_ = false;
            release_loading_texture();
        }
        if (bg_fade_active_)
            clear_prev_bg();
        trans_active_ = false;
        return;
    }
    if (waiting_ && !line_fully_shown_) {
        line_fully_shown_ = true;
        line_done_elapsed_ = -1.f;
        return;
    }
    waiting_ = false;
    run_until_pause();
    if (++lines_since_autosave_ >= 25) {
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

} // namespace lr
