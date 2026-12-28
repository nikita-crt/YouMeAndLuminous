#include "meta_state.hpp"

#include <fstream>
#include <sstream>

namespace lr {

void MetaState::load(const std::string &data_dir) {
    cfg_path_ = data_dir + "/meta_state.cfg";
    lines_.clear();

    // Load user-extracted meta reaction lines (<voice_key>\t<line>).
    if (std::ifstream mf(data_dir + "/meta_lines.txt"); mf.is_open()) {
        std::string row;
        while (std::getline(mf, row)) {
            if (!row.empty() && row.back() == '\r')
                row.pop_back();
            const std::size_t tab = row.find('\t');
            if (tab != std::string::npos && tab > 0) {
                lines_[row.substr(0, tab)] = row.substr(tab + 1);
            }
        }
    }

    // Load persistent lock/route flags.
    std::ifstream in(cfg_path_);
    if (!in.is_open())
        return;
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string k = line.substr(0, eq);
        const std::string v = line.substr(eq + 1);
        const int iv = std::atoi(v.c_str());
        if (k == "saveload_lock")
            saveload_lock = (iv != 0);
        else if (k == "lock_title")
            lock_title = (iv != 0);
        else if (k == "about_save")
            about_save = (iv != 0);
        else if (k == "c_route")
            c_route = (iv != 0);
        else if (k == "miyuki_true")
            miyuki_true = (iv != 0);
        else if (k == "aoi_true")
            aoi_true = (iv != 0);
        else if (k == "complete")
            complete = (iv != 0);
        else if (k == "save_attempts")
            save_attempts = iv;
        else if (k == "load_attempts")
            load_attempts = iv;
        else if (k == "escape_attempts")
            escape_attempts = iv;
    }
}

void MetaState::save() const {
    if (cfg_path_.empty())
        return;
    std::ofstream out(cfg_path_, std::ios::trunc);
    if (!out.is_open())
        return;
    out << "saveload_lock=" << (saveload_lock ? 1 : 0) << '\n'
        << "lock_title=" << (lock_title ? 1 : 0) << '\n'
        << "about_save=" << (about_save ? 1 : 0) << '\n'
        << "c_route=" << (c_route ? 1 : 0) << '\n'
        << "miyuki_true=" << (miyuki_true ? 1 : 0) << '\n'
        << "aoi_true=" << (aoi_true ? 1 : 0) << '\n'
        << "complete=" << (complete ? 1 : 0) << '\n'
        << "save_attempts=" << save_attempts << '\n'
        << "load_attempts=" << load_attempts << '\n'
        << "escape_attempts=" << escape_attempts << '\n';
}

void MetaState::set_flag(const std::string &flag) {
    bool changed = false;
    if (flag == "saveload_lock" && !saveload_lock) {
        saveload_lock = true;
        changed = true;
    } else if (flag == "lock_title" && !lock_title) {
        lock_title = true;
        changed = true;
    } else if (flag == "about_save" && !about_save) {
        about_save = true;
        saveload_lock = false;
        changed = true;
    } else if (flag == "c_route" && !c_route) {
        c_route = true;
        // Mirrors 0_boot_start:StartBoot: saveload_lock = (!complete && c_route && !about_save)
        if (!complete && !about_save)
            saveload_lock = true;
        changed = true;
    } else if (flag == "miyuki_true" && !miyuki_true) {
        miyuki_true = true;
        changed = true;
    } else if (flag == "aoi_true" && !aoi_true) {
        aoi_true = true;
        changed = true;
    } else if (flag == "complete" && !complete) {
        complete = true;
        // Completing the game restores normal access on subsequent boots.
        saveload_lock = false;
        lock_title = false;
        changed = true;
    }
    if (changed)
        save();
}

void MetaState::clear_flag(const std::string &flag) {
    bool changed = false;
    if (flag == "saveload_lock" && saveload_lock) {
        saveload_lock = false;
        changed = true;
    } else if (flag == "lock_title" && lock_title) {
        lock_title = false;
        changed = true;
    } else if (flag == "about_save" && about_save) {
        about_save = false;
        changed = true;
    }
    if (changed)
        save();
}

void MetaState::unlock_all() {
    saveload_lock = false;
    lock_title = false;
    about_save = false;
    save();
}

std::string MetaState::lookup_line(const std::string &voice_key, const std::string &fallback) const {
    auto it = lines_.find(voice_key);
    if (it != lines_.end() && !it->second.empty())
        return it->second;
    return fallback;
}

std::pair<std::string, std::string> MetaState::next_save_reaction() {
    static const char *const kSeq[] = {
        "z92_0000010a01",
        "z92_0000020a01",
        "z92_0000030a01",
        "z92_0000060a01",
        "z92_0000070a01",
    };
    const int idx = save_attempts < 5 ? save_attempts : 4;
    ++save_attempts;
    save();
    const std::string vk = kSeq[idx];
    return {vk, lookup_line(vk, "Save/Load is currently locked.")};
}

std::pair<std::string, std::string> MetaState::next_load_reaction() {
    const char *const vk = (load_attempts % 2 == 0) ? "z92_0000040a01" : "z92_0000050a01";
    ++load_attempts;
    save();
    return {vk, lookup_line(vk, "Save slots are overridden.")};
}

std::pair<std::string, std::string> MetaState::next_escape_reaction() {
    const char *const vk = "z92_0000150a01";
    ++escape_attempts;
    save();
    return {vk, lookup_line(vk, "Title screen is currently locked.")};
}

} // namespace lr
