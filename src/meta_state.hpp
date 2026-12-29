#pragma once

#include <string>
#include <unordered_map>
#include <vector>

namespace lr {

// Persistent meta / 4th-wall state for You Me and Luminous (Totono).
// Stored in <data_dir>/meta_state.cfg so locks and title changes persist across PSP reboots.
// Zero copyrighted lines are hardcoded here — lines are loaded from <data_dir>/meta_lines.txt
// generated directly from the user's own script.npk during setup.
class MetaState {
public:
    bool saveload_lock = false;
    bool lock_title = false;
    bool about_save = false;
    bool c_route = false;
    bool miyuki_true = false;
    bool aoi_true = false;
    bool complete = false;
    bool hint_file_written = false;
    int save_attempts = 0;
    int load_attempts = 0;
    int escape_attempts = 0;
    int reboot_count = 0;
    std::string player_name = "Player";

    void load(const std::string &data_dir);
    void save() const;

    void set_player_name(const std::string &name);
    // Returns a subtly corrupted version of player_name while meta-locked.
    std::string glitched_name() const;

    // Writes a harmless atmospheric hint note (<data_dir>/MIYUKI.txt) when meta-locked.
    void write_hint_note();
    std::vector<std::string> read_hint_note_lines() const;

    // Returns true when repeated locked Save/Load attempts should trigger a safe fake reboot.
    bool should_trigger_fake_reboot() const;
    void mark_fake_reboot();

    void set_flag(const std::string &flag);
    void clear_flag(const std::string &flag);
    void unlock_all();

    // Returns (voice_key, reaction_text) when the player tries to save while locked.
    std::pair<std::string, std::string> next_save_reaction();
    // Returns (voice_key, reaction_text) when the player tries to load while locked.
    std::pair<std::string, std::string> next_load_reaction();
    // Returns (voice_key, reaction_text) when the player tries to escape/return to title.
    std::pair<std::string, std::string> next_escape_reaction();

    std::string lookup_line(const std::string &voice_key, const std::string &fallback) const;

private:
    std::string data_dir_;
    std::string cfg_path_;
    std::unordered_map<std::string, std::string> lines_;
};

} // namespace lr
