#include "vn_engine.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>

namespace lr {
namespace {

enum SaveReplayOpcode : std::uint8_t {
    OP_TEXT = 1,
    OP_CG = 3,
    OP_CHAR = 4,
    OP_CLEAR_CHAR = 5,
    OP_BGM = 7,
    OP_STOP_BGM = 8,
    OP_BLACKOUT = 11,
    OP_ADD_SELECT = 16,
    OP_START_SELECT = 17,
    OP_IF = 20,
    OP_JUMP = 21,
    OP_ENV_SE = 23,
    OP_STOP_ENV_SE = 24,
    OP_MOVE = 25,
    OP_LEAVE = 26,
    OP_CAMERA = 27,
    OP_TONE = 28,
    OP_ZOOM = 33,
    OP_FX = 34,
};

std::string replay_slot_key(const std::string &name) {
    if (name.size() >= 2 && name[0] == 'c' && std::isalpha(static_cast<unsigned char>(name[1]))) {
        return name.substr(0, 2);
    }
    return name.substr(0, std::min<std::size_t>(4, name.size()));
}

std::string lower_str(std::string s) {
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool is_event_cg_name(const std::string &lower_name) {
    if (lower_name.size() >= 2 && lower_name[0] == 'e' &&
        std::isalpha(static_cast<unsigned char>(lower_name[1]))) {
        return true;
    }
    return lower_name.rfind("sp", 0) == 0;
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
        else if (line.rfind("C ", 0) == 0)
            out.last_select = std::atoi(line.c_str() + 2);
    }
    return true;
}

} // namespace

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
    if (last_select_ != 0)
        out << "C " << last_select_ << '\n';
    return static_cast<bool>(out);
}

bool VnEngine::load_state_file(const std::string &path) {
    SaveState saved;
    if (!read_save_file(path, saved))
        return false;
    if (!load_scenario(saved.scenario, 0, false))
        return false;
    flags_.clear();
    for (int fid : saved.flags)
        flags_.insert(fid);
    last_select_ = saved.last_select;

    struct ReplayChar {
        std::string name;
        int x{};
        int y{};
        int order{};
    };
    std::string final_bg;
    bool final_blackout = false;
    std::vector<ReplayChar> final_chars;
    std::string final_bgm;
    std::string final_env_se;
    std::string final_tone;
    bool has_cam = false;
    int final_cam_x = 0, final_cam_y = 0;
    bool has_zoom = false;
    float final_zoom = 1.f;
    bool final_crt = false;
    bool final_retro = false;
    bool final_glitch = false;
    SDL_Color final_veil_col{0, 0, 0, 255};
    float final_veil_a = 0.f;

    const std::size_t target_pc = std::min(saved.pc, ops_.size());
    const bool saved_on_text = (target_pc > 0 && ops_[target_pc - 1].opcode == OP_TEXT);
    const bool saved_on_select = (target_pc > 0 && ops_[target_pc - 1].opcode == OP_START_SELECT);
    const std::size_t replay_end = (saved_on_text || saved_on_select) ? (target_pc - 1) : target_pc;
    const std::size_t max_steps = ops_.size() * 2u + 64u;
    std::size_t steps = 0;
    while (pc_ < replay_end && ++steps <= max_steps) {
        const Instruction &ins = ops_[pc_++];
        if (ins.opcode == OP_IF && ins.args.size() >= 2) {
            if (!eval_condition(str(ins.args[0]))) {
                const std::size_t tgt = static_cast<std::size_t>(std::strtoull(str(ins.args[1]).c_str(), nullptr, 10));
                if (tgt > pc_ - 1 && tgt <= replay_end)
                    pc_ = tgt;
            }
        } else if (ins.opcode == OP_JUMP && !ins.args.empty()) {
            const std::size_t tgt = static_cast<std::size_t>(std::strtoull(str(ins.args[0]).c_str(), nullptr, 10));
            if (tgt > pc_ - 1 && tgt <= replay_end)
                pc_ = tgt;
        } else if (ins.opcode == OP_CG && !ins.args.empty()) {
            const std::string cg = str(ins.args[0]);
            if (is_event_cg_name(lower_str(cg)))
                final_chars.clear();
            final_bg = cg;
            final_blackout = false;
        } else if (ins.opcode == OP_BLACKOUT) {
            final_blackout = true;
            final_bg = "black";
            final_chars.clear();
        } else if (ins.opcode == OP_CHAR && ins.args.size() >= 4) {
            const std::string bg_low = lower_str(final_bg);
            if (!final_blackout && !is_event_cg_name(bg_low) && bg_low != "black" && bg_low != "white") {
                const std::string ch = lower_str(str(ins.args[0]));
                const int cx = std::atoi(str(ins.args[1]).c_str());
                const int cy = std::atoi(str(ins.args[2]).c_str());
                const int ord = std::atoi(str(ins.args[3]).c_str());
                const std::string sk = replay_slot_key(ch);
                bool replaced = false;
                for (ReplayChar &rc : final_chars) {
                    if (replay_slot_key(rc.name) == sk) {
                        rc.name = ch;
                        rc.x = (cx == 0 && rc.x != 0) ? rc.x : cx;
                        rc.y = (cy == 0 && rc.y != 0) ? rc.y : cy;
                        rc.order = ord;
                        replaced = true;
                        break;
                    }
                }
                if (!replaced)
                    final_chars.push_back(ReplayChar{ch, cx, cy, ord});
                std::stable_sort(final_chars.begin(), final_chars.end(),
                                 [](const ReplayChar &a, const ReplayChar &b) { return a.order < b.order; });
            }
        } else if (ins.opcode == OP_CLEAR_CHAR) {
            const std::string id = ins.args.empty() ? std::string() : lower_str(str(ins.args[0]));
            if (id.empty() || id == "-1") {
                final_chars.clear();
            } else {
                const std::string sk = replay_slot_key(id);
                final_chars.erase(std::remove_if(final_chars.begin(), final_chars.end(),
                                                 [&](const ReplayChar &rc) { return replay_slot_key(rc.name) == sk; }),
                                  final_chars.end());
            }
        } else if (ins.opcode == OP_BGM && !ins.args.empty()) {
            final_bgm = str(ins.args[0]);
        } else if (ins.opcode == OP_STOP_BGM) {
            final_bgm.clear();
        } else if (ins.opcode == OP_ENV_SE && !ins.args.empty()) {
            final_env_se = str(ins.args[0]);
        } else if (ins.opcode == OP_STOP_ENV_SE) {
            final_env_se.clear();
        } else if (ins.opcode == OP_TONE && !ins.args.empty()) {
            final_tone = lower_str(str(ins.args[0]));
        } else if (ins.opcode == OP_CAMERA && ins.args.size() >= 2) {
            final_cam_x = std::atoi(str(ins.args[0]).c_str());
            final_cam_y = std::atoi(str(ins.args[1]).c_str());
            has_cam = true;
        } else if (ins.opcode == OP_ZOOM && ins.args.size() >= 2) {
            final_zoom = std::max(50, std::atoi(str(ins.args[1]).c_str())) / 100.f;
            has_zoom = true;
        } else if (ins.opcode == OP_FX && !ins.args.empty()) {
            const std::string fx = str(ins.args[0]);
            if (fx == "crt_on")
                final_crt = true;
            else if (fx == "crt_off")
                final_crt = false;
            else if (fx == "retro_on")
                final_retro = true;
            else if (fx == "retro_off")
                final_retro = false;
            else if (fx == "glitch_on")
                final_glitch = true;
            else if (fx == "glitch_off")
                final_glitch = false;
            else if (fx == "veil_black") {
                final_veil_col = {0, 0, 0, 255};
                final_veil_a = 255.f;
            } else if (fx == "veil_white") {
                final_veil_col = {255, 255, 255, 255};
                final_veil_a = 255.f;
            } else if (fx == "veil_red") {
                final_veil_col = {168, 16, 22, 255};
                final_veil_a = 255.f;
            } else if (fx == "veil_clear") {
                final_veil_a = 0.f;
            }
        } else if (ins.opcode == OP_ADD_SELECT && !ins.args.empty()) {
            const std::string txt = to_ascii_safe(str(ins.args[0]));
            const std::string hint = ins.args.size() >= 2 ? to_ascii_safe(str(ins.args[1])) : std::string();
            pending_choices_.push_back(ChoiceItem{txt, hint});
        } else if (ins.opcode == OP_START_SELECT) {
            pending_choices_.clear();
        }
    }

    if (!final_bg.empty())
        set_bg(final_bg, false);
    if (final_blackout)
        blackout_ = true;
    for (const ReplayChar &rc : final_chars)
        set_char(rc.name, rc.x, rc.y, rc.order, false);
    if (!final_bgm.empty())
        play_bgm(final_bgm, 0);
    else
        stop_bgm(0);
    if (!final_env_se.empty())
        play_env_se(final_env_se);
    else
        stop_env_se();
    if (!final_tone.empty())
        set_tone(final_tone);
    crt_active_ = final_crt;
    retro_box_active_ = final_retro;
    glitch_active_ = final_glitch;
    veil_color_ = final_veil_col;
    veil_from_a_ = veil_to_a_ = veil_cur_a_ = final_veil_a;
    veil_start_ = -1.f;
    veil_animating_ = false;
    if (has_cam) {
        set_camera(final_cam_x, final_cam_y, 0);
        cam_from_x_ = cam_to_x_;
        cam_from_y_ = cam_to_y_;
        cam_start_ = -1.f;
    }
    if (has_zoom) {
        cam_zoom_from_ = cam_zoom_to_ = final_zoom;
        cam_zoom_start_ = -1.f;
    }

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
