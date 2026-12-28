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
    OP_ENV_SE = 23,
    OP_STOP_ENV_SE = 24,
    OP_TONE = 28,
};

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
